/* Adaptador USB-CAN no CYD (ESP32-2432S028R). Transceiver no CN1: TX (CTX/D) = GPIO22, RX (CRX/R) = GPIO27.
 * SN65HVD230: 3,3 V do proprio CN1. TJA1050/MCP2551: 5 V, e divisor no RX (o ESP32 nao aceita 5 V). */
#include <Arduino.h>
#include <driver/twai.h>
#include <soc/gpio_sig_map.h>
#include <soc/gpio_struct.h>
#include <soc/io_mux_reg.h>
#include <string.h>

#include "protocolo.h"

namespace {
constexpr gpio_num_t kTx = GPIO_NUM_22, kRx = GPIO_NUM_27;

/* Canal fechado: linha em recessivo, sem ocupar o barramento. */
void tx_recessivo()
{
    gpio_set_level(kTx, 1);
    pinMode(kTx, OUTPUT);
    digitalWrite(kTx, HIGH);
}

bool liga(uint32_t taxa, twai_mode_t modo, bool interno = false)
{
    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(kTx, kRx, modo);
    g.tx_queue_len = 8;
    g.rx_queue_len = 512;   /* uma resposta de 1 KB sao 132 quadros seguidos */
    twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();   /* 20 tq, amostra em 80% */
    t.brp = 80000000u / (20u * taxa);
    const twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
    if (twai_driver_install(&g, &t, &f) != ESP_OK) { return false; }
    if (interno) {
        PIN_INPUT_ENABLE(GPIO_PIN_MUX_REG[kTx]);
        gpio_matrix_in(kTx, TWAI_RX_IDX, false);
    }
    if (twai_start() == ESP_OK) { return true; }
    twai_driver_uninstall();
    return false;
}

void desliga()
{
    twai_status_info_t s;
    if (twai_get_status_info(&s) == ESP_OK) {
        twai_stop();
        /* Em recuperacao de bus-off o driver so sai depois de 128 x 11 bits recessivos. */
        for (int i = 0; i < 300 && twai_driver_uninstall() != ESP_OK; ++i) { delay(1); twai_stop(); }
    }
    tx_recessivo();
}

/* Envia 20 quadros para si mesmo e exige todos: um so passa por sorte com o transceiver falhando. interno: o RX do
 * controlador le o proprio pino de TX, sem nada de fora. */
bool laco(uint32_t taxa, bool interno)
{
    bool ok = liga(taxa, TWAI_MODE_NO_ACK, interno);
    for (int n = 0; ok && n < 20; ++n) {
        twai_message_t m = {}, r = {};
        m.self = 1;
        m.identifier = 0x7FF;
        m.data_length_code = 8;
        for (int i = 0; i < 8; ++i) { m.data[i] = uint8_t(0x11 * i + n); }
        ok = twai_transmit(&m, pdMS_TO_TICKS(50)) == ESP_OK && twai_receive(&r, pdMS_TO_TICKS(50)) == ESP_OK
             && r.identifier == m.identifier && memcmp(r.data, m.data, 8) == 0;
    }
    desliga();
    return ok;
}

/* true se o RX voltar ao repouso com o TX ainda em dominante, depois do primeiro 1 us. */
bool dominante_cai()
{
    static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    pinMode(kRx, INPUT);
    tx_recessivo();
    bool caiu = false;
    for (int n = 0; n < 200 && !caiu; ++n) {
        delayMicroseconds(200);
        portENTER_CRITICAL(&mux);
        GPIO.out_w1tc = 1u << kTx;
        const uint32_t t0 = ESP.getCycleCount(), us = ESP.getCpuFreqMHz();
        uint32_t t;
        while ((t = ESP.getCycleCount() - t0) < 50u * us) { caiu = caiu || (t > us && ((GPIO.in >> kRx) & 1u) != 0u); }
        GPIO.out_w1ts = 1u << kTx;
        portEXIT_CRITICAL(&mux);
    }
    return caiu;
}

/* Corrente minima no pino que comanda: se os fios estiverem trocados, ele disputa com a saida do transceiver. */
void niveis(gpio_num_t sai, gpio_num_t le, bool r[4])
{
    for (int p = 0; p < 2; ++p) {
        pinMode(le, p == 0 ? INPUT_PULLUP : INPUT_PULLDOWN);
        for (int n = 0; n < 2; ++n) {
            pinMode(sai, OUTPUT);
            gpio_set_drive_capability(sai, GPIO_DRIVE_CAP_0);
            digitalWrite(sai, n == 0 ? HIGH : LOW);
            delayMicroseconds(500);
            r[2 * p + n] = digitalRead(le) == HIGH;
        }
        pinMode(sai, INPUT);
    }
    gpio_set_drive_capability(sai, GPIO_DRIVE_CAP_DEFAULT);
}

struct Cyd : Placa {
    bool abre(uint32_t taxa) override
    {
        const bool ok = liga(taxa, TWAI_MODE_NORMAL);
        if (!ok) { tx_recessivo(); }
        return ok;
    }
    void fecha() override { desliga(); }
    bool envia(const Quadro &q) override
    {
        twai_message_t m = {};
        m.identifier = q.id;
        m.data_length_code = q.dlc;
        memcpy(m.data, q.data, sizeof m.data);
        return twai_transmit(&m, 0) == ESP_OK;
    }
    /* O controlador le de volta os proprios bits pelo transceiver: prova os pinos, a ligacao e o CI. */
    bool autoteste(uint32_t taxa) override { return laco(taxa, false); }
    void pinos(bool r[10]) override
    {
        r[0] = laco(500000u, true);
        niveis(kTx, kRx, r + 1);
        niveis(kRx, kTx, r + 5);
        r[9] = dominante_cai();
        pinMode(kRx, INPUT);
        tx_recessivo();
    }
    void escreve(const char *p, size_t n) override { Serial.write(reinterpret_cast<const uint8_t *>(p), n); }
};

Cyd g_cyd;
Protocolo g_proto(g_cyd);

void cuida_bus_off()
{
    twai_status_info_t s;
    if (twai_get_status_info(&s) != ESP_OK) { return; }
    if (s.state == TWAI_STATE_BUS_OFF) { twai_initiate_recovery(); }
    if (s.state == TWAI_STATE_STOPPED) { twai_start(); }
}
}  // namespace

void setup()
{
    tx_recessivo();
    Serial.setRxBufferSize(1024);
    Serial.setTxBufferSize(8192);
    Serial.begin(921600);
}

void loop()
{
    while (Serial.available() > 0) { g_proto.recebe(char(Serial.read())); }
    if (!g_proto.aberto()) { return; }
    twai_message_t m;
    for (int i = 0; i < 32 && twai_receive(&m, 0) == ESP_OK; ++i) {
        if (m.extd || m.rtr) { continue; }
        Quadro q{};
        q.id = m.identifier;
        q.dlc = m.data_length_code;
        memcpy(q.data, m.data, sizeof q.data);
        g_proto.quadro(q);
    }
    cuida_bus_off();
}
