#include <Arduino.h>
#include <LovyanGFX.hpp>

#include "painel.h"

Estado g_estado;
std::atomic<Pedido> g_pedido{Pedido::Nenhum};
#ifdef E83_CAPTURA
std::atomic<bool> g_captura{false};
std::atomic<int32_t> g_toque_falso{-1};
#endif

namespace {
constexpr uint32_t kFundo = 0x000000u, kTexto = 0xFFFFFFu, kFraco = 0xA0A0A0u, kBom = 0x40E040u, kRuim = 0xFF6060u,
                   kBotao = 0x204080u, kAviso = 0xFFD040u;
constexpr const char *kNome[4] = {"200", "250", "400", "500"};

struct Botao { int x, y, w, h; };
constexpr Botao kEsq{8, 188, 148, 46}, kDir{164, 188, 148, 46};

struct Foto {
    Modo modo;
    Diag diag;
    uint32_t taxa, tx, rx, tec, rec, bus_off, testes[4], bons[4], resta_s;
    Pedido confirma;
};

constexpr int kSclk = 14, kMosi = 13, kMiso = 12, kDc = 2, kCs = 15;

/* O CYD sai com ILI9341 (ID1 = 0x00) ou ST7789 (medido 0x81 nesta placa; ha lotes com 0x85): le o ID1 antes de escolher.
 * A deteccao pronta da biblioteca so conhece 0x85. */
uint8_t le_id1()
{
    for (int pino : {kSclk, kMosi, kDc, kCs}) { pinMode(pino, OUTPUT); }
    pinMode(kMiso, INPUT);
    digitalWrite(kSclk, LOW);
    digitalWrite(kDc, LOW);
    digitalWrite(kCs, LOW);
    const auto pulso = [] { delayMicroseconds(1); digitalWrite(kSclk, HIGH); delayMicroseconds(1); digitalWrite(kSclk, LOW); };
    for (int i = 7; i >= 0; --i) { digitalWrite(kMosi, 0xDA >> i & 1); pulso(); }
    digitalWrite(kDc, HIGH);
    uint8_t v = 0u;
    for (int i = 0; i < 8; ++i) { delayMicroseconds(1); v = uint8_t(v << 1 | digitalRead(kMiso)); pulso(); }
    digitalWrite(kCs, HIGH);
    return v;
}

class Lcd : public lgfx::LGFX_Device {
public:
    bool prepara()
    {
        const bool ili = le_id1() == 0x00u;
        lgfx::Panel_LCD &p = ili ? static_cast<lgfx::Panel_LCD &>(ili_) : st_;
        {
            auto c = spi_.config();
            c.spi_host = HSPI_HOST;
            c.spi_mode = 0;
            c.spi_3wire = false;
            c.freq_write = 40000000;
            c.freq_read = 16000000;
            c.pin_sclk = kSclk;
            c.pin_mosi = kMosi;
            c.pin_miso = kMiso;
            c.pin_dc = kDc;
            spi_.config(c);
            p.setBus(&spi_);
        }
        {
            auto c = p.config();
            c.pin_cs = kCs;
            c.pin_rst = -1;
            c.pin_busy = -1;
            c.bus_shared = false;
            if (ili) { c.offset_rotation = 2; }
            p.config(c);
        }
        {
            auto c = luz_.config();
            c.pin_bl = 21;
            c.pwm_channel = 7;
            luz_.config(c);
            p.light(&luz_);
        }
        {
            auto c = toque_.config();
            c.x_min = 300;
            c.x_max = 3900;
            c.y_min = 3700;
            c.y_max = 200;
            c.pin_int = -1;
            c.bus_shared = false;
            c.spi_host = -1;   /* barramento proprio, por software */
            c.pin_sclk = 25;
            c.pin_mosi = 32;
            c.pin_miso = 39;
            c.pin_cs = 33;
            if (!ili) { c.offset_rotation = 2; }
            toque_.config(c);
            p.touch(&toque_);
        }
        setPanel(&p);
        return init();
    }

private:
    lgfx::Panel_ILI9341 ili_;
    lgfx::Panel_ST7789 st_;
    lgfx::Bus_SPI spi_;
    lgfx::Light_PWM luz_;
    lgfx::Touch_XPT2046 toque_;
};

Lcd g_lcd;
LGFX_Sprite g_tela(&g_lcd);

void fotografa(Foto &f)
{
    const Estado &e = g_estado;
    f.modo = e.modo;
    f.diag = e.diag;
    f.taxa = e.taxa;
    f.tx = e.tx;
    f.rx = e.rx;
    f.tec = e.tec;
    f.rec = e.rec;
    f.bus_off = e.bus_off;
    for (int i = 0; i < 4; ++i) { f.testes[i] = e.testes[i]; f.bons[i] = e.bons[i]; }
    f.resta_s = e.resta_s;
}

void escreve(int x, int y, uint32_t cor, const lgfx::IFont *fonte, const char *fmt, ...) __attribute__((format(printf, 5, 6)));
void escreve(int x, int y, uint32_t cor, const lgfx::IFont *fonte, const char *fmt, ...)
{
    char s[64];
    va_list a;
    va_start(a, fmt);
    vsnprintf(s, sizeof s, fmt, a);
    va_end(a);
    g_tela.setTextColor(g_tela.color888(cor >> 16, cor >> 8, cor));
    g_tela.setFont(fonte);
    g_tela.drawString(s, x, y);
}

void botao(const Botao &b, const char *nome)
{
    g_tela.fillRoundRect(b.x, b.y, b.w, b.h, 6, g_tela.color888(kBotao >> 16, kBotao >> 8 & 0xFFu, kBotao & 0xFFu));
    g_tela.setTextDatum(lgfx::middle_center);
    escreve(b.x + b.w / 2, b.y + b.h / 2, kTexto, &fonts::DejaVu18, "%s", nome);
    g_tela.setTextDatum(lgfx::top_left);
}

void resultados(const Foto &f, int y)
{
    for (int i = 0; i < 4; ++i, y += 24) {
        const bool tudo = f.testes[i] != 0u && f.bons[i] == f.testes[i];
        escreve(8, y, kTexto, &fonts::DejaVu18, "%s kbit/s", kNome[i]);
        if (f.testes[i] == 0u) {
            escreve(150, y, kFraco, &fonts::DejaVu18, "-");
        } else {
            escreve(150, y, tudo ? kBom : kRuim, &fonts::DejaVu18, "%s %u/%u", tudo ? "ok" : "falha", unsigned(f.bons[i]),
                    unsigned(f.testes[i]));
        }
    }
}

void desenha(const Foto &f)
{
    g_tela.fillScreen(kFundo);
    g_tela.setTextDatum(lgfx::top_left);
    escreve(8, 6, kTexto, &fonts::DejaVu18, "E83 CAN");
    if (f.taxa != 0u) {
        escreve(130, 6, kBom, &fonts::DejaVu18, "PC: %u kbit/s", unsigned(f.taxa / 1000u));
    } else {
        escreve(130, 6, kFraco, &fonts::DejaVu18, "PC: canal fechado");
    }
    g_tela.drawFastHLine(0, 30, 320, g_tela.color888(80, 80, 80));

    if (f.taxa != 0u) {
        escreve(8, 44, kTexto, &fonts::DejaVu18, "Enviados  %u", unsigned(f.tx));
        escreve(8, 72, kTexto, &fonts::DejaVu18, "Recebidos %u", unsigned(f.rx));
        escreve(8, 100, f.tec >= 96u || f.rec >= 96u ? kRuim : kTexto, &fonts::DejaVu18, "Erros: envio %u, recepcao %u",
                unsigned(f.tec), unsigned(f.rec));
        if (f.bus_off != 0u) { escreve(8, 128, kRuim, &fonts::DejaVu18, "Barramento caiu %u vezes", unsigned(f.bus_off)); }
        escreve(8, 200, kFraco, &fonts::DejaVu12, "Em uso pelo computador");
        return;
    }
    if (f.confirma != Pedido::Nenhum) {
        escreve(8, 44, kAviso, &fonts::DejaVu18, "A ECU esta desligada do CAN?");
        escreve(8, 76, kTexto, &fonts::DejaVu12, "O teste transmite no barramento: deixe so");
        escreve(8, 94, kTexto, &fonts::DejaVu12, "o modulo e o resistor em CANH e CANL.");
        botao(kEsq, "Sim, seguir");
        botao(kDir, "Voltar");
        return;
    }
    if (f.modo == Modo::Medindo) {
        escreve(8, 38, kAviso, &fonts::DejaVu18, "Meca no modulo: %u s", unsigned(f.resta_s));
        escreve(8, 68, kTexto, &fonts::DejaVu18, "3V3 - GND: 3,0 a 3,6 V");
        escreve(8, 94, kTexto, &fonts::DejaVu18, "CANH - CANL: 1,5 a 3 V");
        escreve(8, 126, kFraco, &fonts::DejaVu12, "O sinal fica acionado ate o tempo acabar.");
        botao(kEsq, "Parar");
        return;
    }
    resultados(f, 36);
    const Texto t = texto(f.diag);
    escreve(8, 136, f.diag == Diag::Ok ? kBom : kAviso, &fonts::DejaVu18, "%s", t.a);
    escreve(8, 162, kTexto, &fonts::DejaVu12, "%s", t.b);
    if (f.modo == Modo::Testando) {
        botao(kEsq, "Parar");
    } else {
        botao(kEsq, "Testar");
        botao(kDir, "Medir");
    }
}

bool dentro(const Botao &b, int x, int y) { return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h; }

void toque(Foto &f, int x, int y)
{
    const bool esq = dentro(kEsq, x, y), dir = dentro(kDir, x, y);
    if (f.taxa != 0u || (!esq && !dir)) { return; }
    if (f.confirma != Pedido::Nenhum) {
        if (esq) { g_pedido = f.confirma; }
        f.confirma = Pedido::Nenhum;
    } else if (f.modo != Modo::Parado) {
        if (esq) { g_pedido = Pedido::Parar; }
    } else {
        f.confirma = esq ? Pedido::Testar : Pedido::Medir;
    }
}

#ifdef E83_CAPTURA
void captura()
{
    static uint16_t linha[320];
    for (int y = 0; y < 240; ++y) {
        g_lcd.readRect(0, y, 320, 1, linha);
        Serial.write(reinterpret_cast<const uint8_t *>(linha), sizeof linha);
    }
}
#endif

void tarefa(void *)
{
    if (!g_lcd.prepara()) { vTaskDelete(nullptr); }   /* o adaptador segue so pela USB */
    g_lcd.setRotation(1);
    g_tela.setColorDepth(8);
    if (g_tela.createSprite(320, 240) == nullptr) { vTaskDelete(nullptr); }
    Foto f, antes;
    memset(&f, 0, sizeof f);
    memset(&antes, 0xFF, sizeof antes);
    uint32_t luz = ~0u;
    bool apertado = false;
    for (;;) {
        if (g_estado.luz != luz) { luz = g_estado.luz; g_lcd.setBrightness(uint8_t(luz)); }
        fotografa(f);
        if (f.taxa != 0u) { f.confirma = Pedido::Nenhum; }
        int32_t x = 0, y = 0;
        const bool agora = g_lcd.getTouch(&x, &y) != 0;
        if (agora && !apertado) { toque(f, x, y); }
        apertado = agora;
#ifdef E83_CAPTURA
        const int32_t falso = g_toque_falso.exchange(-1);
        if (falso >= 0) { toque(f, falso / 1000, falso % 1000); }
#endif
        if (memcmp(&f, &antes, sizeof f) != 0) {
            desenha(f);
            g_tela.pushSprite(0, 0);
            antes = f;
        }
#ifdef E83_CAPTURA
        if (g_captura.exchange(false)) { captura(); }
#endif
        delay(60);
    }
}
}  // namespace

void painel_inicia() { xTaskCreatePinnedToCore(tarefa, "painel", 8192, nullptr, 1, nullptr, 0); }
