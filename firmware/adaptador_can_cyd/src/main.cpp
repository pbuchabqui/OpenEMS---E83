/* Adaptador USB-CAN no CYD (ESP32-2432S028R). Transceiver no CN1: TX (CTX/D) = GPIO22, RX (CRX/R) = GPIO27.
 * SN65HVD230: 3,3 V do proprio CN1. TJA1050/MCP2551: 5 V, e divisor no RX (o ESP32 nao aceita 5 V). */
#include <Arduino.h>
#include <driver/twai.h>
#include <soc/gpio_sig_map.h>
#include <soc/gpio_struct.h>
#include <soc/io_mux_reg.h>
#include <string.h>

#include "painel.h"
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
        if (ok) {
            g_estado.tx = g_estado.rx = g_estado.tec = g_estado.rec = g_estado.bus_off = 0u;
            g_estado.taxa = taxa;
        }
        return ok;
    }
    void fecha() override { desliga(); g_estado.taxa = 0u; }
    bool envia(const Quadro &q) override
    {
        twai_message_t m = {};
        m.identifier = q.id;
        m.data_length_code = q.dlc;
        memcpy(m.data, q.data, sizeof m.data);
        const bool ok = twai_transmit(&m, 0) == ESP_OK;
        if (ok) { ++g_estado.tx; }
        return ok;
    }
    /* O controlador le de volta os proprios bits pelo transceiver: prova os pinos, a ligacao e o CI. */
    bool autoteste(uint32_t taxa) override
    {
        const bool ok = laco(taxa, false);
        for (int i = 0; i < 4; ++i) {
            if (kTaxas[i] == taxa) { ++g_estado.testes[i]; if (ok) { ++g_estado.bons[i]; } }
        }
        return ok;
    }
    void pinos(bool r[10]) override
    {
        r[0] = laco(500000u, true);
        niveis(kTx, kRx, r + 1);
        niveis(kRx, kTx, r + 5);
        r[9] = dominante_cai();
        bool c[10];
        memcpy(c, r, sizeof c);
        g_estado.diag = diagnostico(c);
        pinMode(kRx, INPUT);
        tx_recessivo();
    }
    void luz(uint8_t v) override { g_estado.luz = v; }
    void escreve(const char *p, size_t n) override { Serial.write(reinterpret_cast<const uint8_t *>(p), n); }
};

Cyd g_cyd;
Protocolo g_proto(g_cyd);

void cuida_bus_off()
{
    twai_status_info_t s;
    if (twai_get_status_info(&s) != ESP_OK) { return; }
    g_estado.tec = s.tx_error_counter;
    g_estado.rec = s.rx_error_counter;
    if (s.state == TWAI_STATE_BUS_OFF) { ++g_estado.bus_off; twai_initiate_recovery(); }
    if (s.state == TWAI_STATE_STOPPED) { twai_start(); }
}

constexpr uint32_t kMedirMs = 20000u;
uint32_t g_fim = 0u;
int g_vez = 0;
bool g_rodada_ok = true;

void para_local()
{
    if (g_estado.modo == Modo::Parado) { return; }
    tx_recessivo();
    g_estado.modo = Modo::Parado;
}

/* Testes pedidos na tela. So com o canal fechado, e o PC tem prioridade: qualquer byte dele encerra o teste. */
void cuida_local()
{
    switch (g_pedido.exchange(Pedido::Nenhum)) {
    case Pedido::Nenhum: break;
    case Pedido::Parar: para_local(); break;
    case Pedido::Testar:
        for (int i = 0; i < 4; ++i) { g_estado.testes[i] = 0u; g_estado.bons[i] = 0u; }
        g_estado.diag = Diag::Nenhum;
        g_vez = 0;
        g_rodada_ok = true;
        g_estado.modo = Modo::Testando;
        break;
    case Pedido::Medir:
        g_fim = millis() + kMedirMs;
        g_estado.resta_s = kMedirMs / 1000u;
        g_estado.modo = Modo::Medindo;
        digitalWrite(kTx, LOW);
        break;
    }
    if (g_estado.modo == Modo::Testando) {
        g_rodada_ok = g_cyd.autoteste(kTaxas[g_vez]) && g_rodada_ok;
        if (++g_vez < 4) { return; }
        g_vez = 0;
        if (g_rodada_ok) {
            g_estado.diag = Diag::Ok;
        } else {
            bool r[10];
            g_cyd.pinos(r);
        }
        g_rodada_ok = true;
    } else if (g_estado.modo == Modo::Medindo) {
        const int32_t resta = int32_t(g_fim - millis());
        if (resta <= 0) { para_local(); } else { g_estado.resta_s = uint32_t(resta + 999) / 1000u; }
    }
}

#ifdef E83_CAPTURA
bool captura_consome(char c)
{
    static int falta = 0;
    static int32_t v = 0;
    if (falta > 0) {
        v = v * 10 + (c - '0');
        if (--falta == 0) { g_toque_falso = v; }
        return true;
    }
    if (c == 'S') { g_captura = true; return true; }
    if (c == 'K') { falta = 6; v = 0; return true; }
    return false;
}
#endif
}  // namespace

void setup()
{
    tx_recessivo();
    Serial.setRxBufferSize(1024);
    Serial.setTxBufferSize(8192);
    esp_log_level_set("*", ESP_LOG_NONE);   /* a serial e so do protocolo */
    Serial.begin(921600);
    painel_inicia();
}

void loop()
{
    while (Serial.available() > 0) {
        const char c = char(Serial.read());
#ifdef E83_CAPTURA
        if (captura_consome(c)) { continue; }
#endif
        para_local();
        g_proto.recebe(c);
    }
    if (!g_proto.aberto()) { cuida_local(); return; }
    g_pedido = Pedido::Nenhum;
    twai_message_t m;
    for (int i = 0; i < 32 && twai_receive(&m, 0) == ESP_OK; ++i) {
        if (m.extd || m.rtr) { continue; }
        Quadro q{};
        q.id = m.identifier;
        q.dlc = m.data_length_code;
        memcpy(q.data, m.data, sizeof q.data);
        ++g_estado.rx;
        g_proto.quadro(q);
    }
    cuida_bus_off();
}
