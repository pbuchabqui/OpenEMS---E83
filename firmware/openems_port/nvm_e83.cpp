// Contrato de NVM do OpenEMS (hal/flash.h) na E83, sobre o log de registros (nvm_log.h) e o driver da Flash
// (mpc5565/flash_nvm.c). Substitui o hal/stm32h562/flash.cpp, que mistura registradores do STM32 com a logica.
//
// Mesma semantica do STM32 para quem chama:
//   - mapas adaptativos (LTFT, knock, LTFT aditivo), registro da calibracao do ETB e historico de DTC em RAM, com
//     flags de sujo; o flush grava a imagem do "setor 0" (o mesmo layout: LTF3 + CRC dos mapas, EtbCalRecord,
//     NvmDtcRecord) como um registro do log. Limite de 1 flush por kMinAdaptiveFlushIntervalMs, salvo pedido
//     imediato (Z, calibracao do ETB);
//   - paginas de calibracao 0..10 gravadas na hora (nvm_save_calibration) e lidas no boot.
// O que muda:
//   - cada gravacao e um registro anexado (ms), sem apagar; o apagamento so acontece na compactacao do log, que
//     roda de dentro do nvm_flush_adaptive_maps. O main so chama o flush com o motor parado ou com uma compactacao
//     em curso (nvm_adaptive_flush_active), entao um apagamento novo nunca comeca com o motor girando. Para a
//     compactacao pedida por uma gravacao de calibracao rodar mesmo sem mapa sujo, nvm_adaptive_maps_dirty() tambem
//     responde true quando o log pede servico;
//   - durante a compactacao (apagamento de ate 5 s ou copia), gravar calibracao falha e o chamador tenta de novo,
//     como no STM32 durante o flush do setor 0;
//   - "sujo" so anuncia trabalho possivel. O power_latch.cpp do OpenEMS segura o rele principal depois da chave
//     enquanto nvm_adaptive_maps_dirty() for true (ate a carencia de max + 60 s). Se nao ha como gravar (apagamento
//     desligado pelo portao E83_NVM_ERASE_VERIFIED, sem clock, ou 3 falhas de apagamento desde o boot) e o log nao
//     aceita o registro, o flush desiste e o sujo deixa de ser anunciado ate a proxima mudanca;
//   - leitura de calibracao aceita prefixo (o OpenEMS le so a versao de layout da pagina 0) e confere o CRC;
//   - nvm_boot_first_op: a operacao sacrificial e da errata ES0565 do STM32; aqui nao roda (ran = 0).
// A leitura da Flash liga MSR[EE] (flash_nvm.h): nada daqui pode ser chamado de ISR ou de secao critica.
#include "hal/flash.h"

#include <cstddef>
#include <cstring>

#include "hal/crc32.h"
#include "hal/etb_driver.h"
#include "nvm_layout.h"
#include "nvm_log.h"

namespace {

using e83::nvm::Status;

constexpr uint8_t kIdAdaptive = 0u;
constexpr uint8_t kIdCalPage0 = 1u;   // pagina p -> id 1 + p
constexpr uint8_t kCalPages = 11u;
constexpr uint32_t kImageBytes = ems::hal::kNvmDtcOffset + sizeof(ems::hal::NvmDtcRecord);
static_assert(kImageBytes <= e83::nvm::kMaxLen, "imagem adaptativa maior que um registro do log");
static_assert(kIdCalPage0 + kCalPages <= e83::nvm::kMaxIds, "ids do log");
// Reserva: abaixo disso a compactacao e pedida. Cabe um jogo inteiro de paginas (~3,3 KB) mais a imagem adaptativa
// (0,7 KB) com cabecalhos, para uma sessao de ajuste com o motor girando nao ficar sem espaco.
constexpr uint32_t kReserve = 8192u;

// Inicializado como constante (construtor constexpr): o link_openems.sh confere que o .init_array fica vazio.
e83::nvm::Log g_log(E83_NVM_BLOCK_SIZE, kReserve);
bool g_mounted = false;

void ensure_mounted() noexcept {
    if (!g_mounted) { g_log.mount(); g_mounted = true; }
}

int8_t g_ltft_ram[ems::hal::kNvmLtftDim][ems::hal::kNvmLtftDim] = {};
int8_t g_knock_ram[8][8] = {};
int8_t g_ltft_add_ram[ems::hal::kNvmLtftAddDim][ems::hal::kNvmLtftAddDim] = {};
bool g_ltft_dirty = false, g_knock_dirty = false, g_ltft_add_dirty = false;
ems::hal::EtbCalRecord g_etbcal_ram{};
bool g_etbcal_dirty = false;
ems::hal::NvmDtcRecord g_dtc_ram{};
bool g_dtc_dirty = false;
uint32_t g_nvm_now_ms = 0u, g_last_adaptive_flush_ms = 0u;
bool g_adaptive_flush_asap = false;
bool g_flush_stuck = false;   // o log recusou a imagem e nao ha como compactar: nao anunciar sujo
constexpr uint32_t kMaxEraseFailures = 3u;
// Ultima imagem adaptativa lida ou gravada: o EtbCalRecord e o NvmDtcRecord dela valem quando o shadow nao vale.
alignas(4) uint8_t g_image[kImageBytes] = {};
alignas(4) uint8_t g_pack[kImageBytes] = {};

uint32_t etb_cal_crc32(const ems::hal::EtbCalRecord& rec) noexcept {
    return ems::hal::crc32_calc(reinterpret_cast<const uint8_t*>(&rec), sizeof(rec) - sizeof(rec.crc32));
}
bool etb_cal_record_ok(const ems::hal::EtbCalRecord& rec) noexcept {
    return rec.magic == ems::hal::ETB_CAL_RECORD_MAGIC && rec.version == ems::hal::ETB_CAL_RECORD_VERSION &&
           rec.crc32 == etb_cal_crc32(rec);
}
uint32_t dtc_record_crc(const ems::hal::NvmDtcRecord& rec) noexcept {
    return ems::hal::crc32_calc(reinterpret_cast<const uint8_t*>(&rec),
                                static_cast<uint32_t>(offsetof(ems::hal::NvmDtcRecord, crc32)));
}

bool maps_dirty() noexcept {
    return g_ltft_dirty || g_knock_dirty || g_ltft_add_dirty || g_etbcal_dirty || g_dtc_dirty;
}

bool erase_possible() noexcept {
    return e83_nvm_port_erase_enabled() && g_log.erase_failures() < kMaxEraseFailures;
}

// O log pede compactacao e ela pode rodar (ou ja esta rodando).
bool service_pending() noexcept {
    return g_log.compacting() || (g_log.needs_service() && erase_possible());
}

void stamp_adaptive_header(uint8_t* img) noexcept {
    const uint32_t magic = ems::hal::kNvmLayoutMagic;
    std::memcpy(img + ems::hal::kNvmOffLayoutMagic, &magic, sizeof(magic));
    const uint32_t crc = ems::hal::nvm_adaptive_maps_crc(img);
    std::memcpy(img + ems::hal::kNvmOffMapsCrc, &crc, sizeof(crc));
}

void pack_adaptive(uint8_t* img) noexcept {
    std::memcpy(img, g_image, kImageBytes);
    std::memcpy(img + ems::hal::kNvmOffLtft, g_ltft_ram, sizeof(g_ltft_ram));
    std::memcpy(img + ems::hal::kNvmOffKnock, g_knock_ram, sizeof(g_knock_ram));
    std::memcpy(img + ems::hal::kNvmOffLtftAdd, g_ltft_add_ram, sizeof(g_ltft_add_ram));
    stamp_adaptive_header(img);
    std::memset(img + ems::hal::kNvmReservedOffset, 0, ems::hal::kNvmEtbCalOffset - ems::hal::kNvmReservedOffset);
    if (etb_cal_record_ok(g_etbcal_ram)) {
        std::memcpy(img + ems::hal::kNvmEtbCalOffset, &g_etbcal_ram, sizeof(g_etbcal_ram));
    }
    if (ems::hal::nvm_dtc_record_ok(g_dtc_ram)) {
        std::memcpy(img + ems::hal::kNvmDtcOffset, &g_dtc_ram, sizeof(g_dtc_ram));
    }
}

}  // namespace

namespace ems::hal {

// ---- Puras (mesmas do STM32) -------------------------------------------------------------------------------------
uint32_t nvm_adaptive_maps_crc(const uint8_t* sector) noexcept {
    if (sector == nullptr) { return 0u; }
    return crc32_calc(sector, kNvmOffLayoutMagic);
}

bool nvm_adaptive_sector_valid(const uint8_t* sector) noexcept {
    if (sector == nullptr) { return false; }
    uint32_t magic = 0u, stored = 0u;
    std::memcpy(&magic, sector + kNvmOffLayoutMagic, sizeof(magic));
    if (magic != kNvmLayoutMagic) { return false; }
    std::memcpy(&stored, sector + kNvmOffMapsCrc, sizeof(stored));
    return stored == nvm_adaptive_maps_crc(sector);
}

bool nvm_dtc_record_ok(const NvmDtcRecord& rec) noexcept {
    return rec.magic == DTC_RECORD_MAGIC && rec.version == DTC_RECORD_VERSION && rec.count <= kNvmDtcMaxCodes &&
           rec.crc32 == dtc_record_crc(rec);
}

void nvm_dtc_record_seal(NvmDtcRecord& rec) noexcept {
    rec.magic = DTC_RECORD_MAGIC;
    rec.version = DTC_RECORD_VERSION;
    if (rec.count > kNvmDtcMaxCodes) { rec.count = kNvmDtcMaxCodes; }
    for (uint8_t i = 0u; i < sizeof(rec.pad); ++i) { rec.pad[i] = 0u; }
    rec.crc32 = dtc_record_crc(rec);
}

// ---- Mapas adaptativos em RAM --------------------------------------------------------------------------------------
bool nvm_write_ltft(uint8_t rpm_i, uint8_t load_i, int8_t val) noexcept {
    if (rpm_i >= kNvmLtftDim || load_i >= kNvmLtftDim) { return false; }
    if (g_ltft_ram[rpm_i][load_i] != val) { g_ltft_ram[rpm_i][load_i] = val; g_ltft_dirty = true; g_flush_stuck = false; }
    return true;
}
int8_t nvm_read_ltft(uint8_t rpm_i, uint8_t load_i) noexcept {
    if (rpm_i >= kNvmLtftDim || load_i >= kNvmLtftDim) { return 0; }
    return g_ltft_ram[rpm_i][load_i];
}
bool nvm_write_ltft_add(uint8_t rpm_i, uint8_t load_i, int8_t val_50us) noexcept {
    if (rpm_i >= kNvmLtftAddDim || load_i >= kNvmLtftAddDim) { return false; }
    if (g_ltft_add_ram[rpm_i][load_i] != val_50us) { g_ltft_add_ram[rpm_i][load_i] = val_50us; g_ltft_add_dirty = true; g_flush_stuck = false; }
    return true;
}
int8_t nvm_read_ltft_add(uint8_t rpm_i, uint8_t load_i) noexcept {
    if (rpm_i >= kNvmLtftAddDim || load_i >= kNvmLtftAddDim) { return 0; }
    return g_ltft_add_ram[rpm_i][load_i];
}
bool nvm_write_knock(uint8_t rpm_i, uint8_t load_i, int8_t retard_deci_deg) noexcept {
    if (rpm_i >= 8u || load_i >= 8u) { return false; }
    if (g_knock_ram[rpm_i][load_i] != retard_deci_deg) { g_knock_ram[rpm_i][load_i] = retard_deci_deg; g_knock_dirty = true; g_flush_stuck = false; }
    return true;
}
int8_t nvm_read_knock(uint8_t rpm_i, uint8_t load_i) noexcept {
    if (rpm_i >= 8u || load_i >= 8u) { return 0; }
    return g_knock_ram[rpm_i][load_i];
}
void nvm_reset_knock_map() noexcept {
    std::memset(g_knock_ram, 0, sizeof(g_knock_ram));
    g_knock_dirty = true;
    g_flush_stuck = false;
}

bool nvm_load_adaptive_maps() noexcept {
    ensure_mounted();
    // Magic + CRC: registro ausente, layout antigo ou corrompido -> zera e marca sujo; o flush regrava.
    alignas(4) uint8_t img[kImageBytes];
    if (g_log.read(kIdAdaptive, img, kImageBytes) != Status::Ok || !nvm_adaptive_sector_valid(img)) {
        std::memset(g_ltft_ram, 0, sizeof(g_ltft_ram));
        std::memset(g_knock_ram, 0, sizeof(g_knock_ram));
        std::memset(g_ltft_add_ram, 0, sizeof(g_ltft_add_ram));
        std::memset(&g_etbcal_ram, 0, sizeof(g_etbcal_ram));
        std::memset(&g_dtc_ram, 0, sizeof(g_dtc_ram));
        std::memset(g_image, 0, sizeof(g_image));
        g_ltft_dirty = g_knock_dirty = g_ltft_add_dirty = true;
        g_etbcal_dirty = g_dtc_dirty = false;
        return true;
    }
    std::memcpy(g_image, img, kImageBytes);
    std::memcpy(g_ltft_ram, img + kNvmOffLtft, sizeof(g_ltft_ram));
    std::memcpy(g_knock_ram, img + kNvmOffKnock, sizeof(g_knock_ram));
    std::memcpy(g_ltft_add_ram, img + kNvmOffLtftAdd, sizeof(g_ltft_add_ram));
    std::memcpy(&g_etbcal_ram, img + kNvmEtbCalOffset, sizeof(g_etbcal_ram));
    std::memcpy(&g_dtc_ram, img + kNvmDtcOffset, sizeof(g_dtc_ram));
    g_ltft_dirty = g_knock_dirty = g_ltft_add_dirty = g_etbcal_dirty = g_dtc_dirty = false;
    return true;
}

void nvm_set_now_ms(uint32_t now_ms) noexcept { g_nvm_now_ms = now_ms; }
void nvm_request_adaptive_flush_now() noexcept { g_adaptive_flush_asap = true; }
bool nvm_adaptive_flush_active() noexcept { return g_log.compacting(); }
bool nvm_adaptive_maps_dirty() noexcept { return (maps_dirty() && !g_flush_stuck) || service_pending(); }

bool nvm_flush_adaptive_maps() noexcept {
    ensure_mounted();
    // O main so chama com o motor parado ou com a compactacao em curso: pode comecar um apagamento.
    g_log.service(true);
    if (g_log.compacting()) { return false; }
    if (!maps_dirty()) { return true; }
    if (g_flush_stuck && !service_pending()) { return true; }   // nada a fazer ate poder compactar
    if (!g_adaptive_flush_asap && g_last_adaptive_flush_ms != 0u &&
        g_nvm_now_ms - g_last_adaptive_flush_ms < kMinAdaptiveFlushIntervalMs) {
        return true;   // adia: continua sujo, o main reagenda
    }
    pack_adaptive(g_pack);
    const Status st = g_log.append(kIdAdaptive, g_pack, kImageBytes);
    if (st != Status::Ok) {
        // Sem espaco, compactacao em curso ou falha: continua sujo; a proxima chamada faz o servico do log. Sem
        // como compactar, desiste (o sujo deixa de ser anunciado, e o rele do pos-funcionamento solta).
        g_flush_stuck = !service_pending();
        return g_flush_stuck;
    }
    g_flush_stuck = false;
    std::memcpy(g_image, g_pack, kImageBytes);
    g_ltft_dirty = g_knock_dirty = g_ltft_add_dirty = g_etbcal_dirty = g_dtc_dirty = false;
    g_adaptive_flush_asap = false;
    g_last_adaptive_flush_ms = g_nvm_now_ms;
    return true;
}

// ---- Calibracao do ETB e historico de DTC (no registro adaptativo) --------------------------------------------------
bool nvm_save_etb_cal(const EtbCalRecord* rec) noexcept {
    if (rec == nullptr) { return false; }
    EtbCalRecord w = *rec;
    w.magic = ETB_CAL_RECORD_MAGIC;
    w.version = ETB_CAL_RECORD_VERSION;
    w.reserved = 0u;
    w.crc32 = 0u;
    w.crc32 = etb_cal_crc32(w);
    g_etbcal_ram = w;
    g_etbcal_dirty = true;
    g_flush_stuck = false;
    g_adaptive_flush_asap = true;   // nao esperar o limite de 60 s
    return true;
}

bool nvm_load_etb_cal(EtbCalRecord* out) noexcept {
    if (out == nullptr) { return false; }
    if (etb_cal_record_ok(g_etbcal_ram)) { *out = g_etbcal_ram; return true; }
    std::memcpy(out, g_image + kNvmEtbCalOffset, sizeof(EtbCalRecord));
    if (!etb_cal_record_ok(*out)) { return false; }
    g_etbcal_ram = *out;
    return true;
}

bool nvm_save_dtc(const NvmDtcRecord* rec) noexcept {
    if (rec == nullptr || rec->count > kNvmDtcMaxCodes) { return false; }
    NvmDtcRecord w = *rec;
    nvm_dtc_record_seal(w);
    g_dtc_ram = w;
    g_dtc_dirty = true;
    g_flush_stuck = false;
    return true;
}

bool nvm_load_dtc(NvmDtcRecord* out) noexcept {
    if (out == nullptr) { return false; }
    if (nvm_dtc_record_ok(g_dtc_ram)) { *out = g_dtc_ram; return true; }
    std::memcpy(out, g_image + kNvmDtcOffset, sizeof(NvmDtcRecord));
    if (!nvm_dtc_record_ok(*out)) { return false; }
    g_dtc_ram = *out;
    return true;
}

// ---- Paginas de calibracao ---------------------------------------------------------------------------------------
bool nvm_save_calibration(uint8_t page, const uint8_t* data, uint16_t len) noexcept {
    if (page >= kCalPages || data == nullptr || len == 0u || len > e83::nvm::kMaxLen) { return false; }
    ensure_mounted();
    if (g_log.compacting()) { return false; }   // o chamador (UI) recebe falha e tenta de novo
    // Como no STM32: a gravacao e sincrona (alguns ms; ate ~50 ms no pior caso do DS para 800 B) e o slot do ETB
    // nao roda ate ela terminar, entao a ponte H vai para PWM 0 (mola de limp-home) em vez de segurar o ultimo duty.
    etb_driver_shutdown();
    return g_log.append(static_cast<uint8_t>(kIdCalPage0 + page), data, len) == Status::Ok;
}

bool nvm_load_calibration(uint8_t page, uint8_t* data, uint16_t len) noexcept {
    if (page >= kCalPages || data == nullptr || len == 0u || len > e83::nvm::kMaxLen) { return false; }
    ensure_mounted();
    return g_log.read(static_cast<uint8_t>(kIdCalPage0 + page), data, len) == Status::Ok;
}

// ---- Operacao sacrificial do boot (errata ES0565 do STM32): nao se aplica --------------------------------------------
void nvm_boot_first_op(bool) noexcept {}
NvmBootOpDiag nvm_boot_first_op_diag() noexcept { return NvmBootOpDiag{}; }

}  // namespace ems::hal

#if defined(E83_HOST_TEST)
// Teste de host: religa a ECU (zera os shadows e remonta o log na proxima chamada).
void e83_nvm_test_reboot() noexcept {
    g_mounted = false;
    g_log = e83::nvm::Log(E83_NVM_BLOCK_SIZE, kReserve);
    std::memset(g_ltft_ram, 0, sizeof(g_ltft_ram));
    std::memset(g_knock_ram, 0, sizeof(g_knock_ram));
    std::memset(g_ltft_add_ram, 0, sizeof(g_ltft_add_ram));
    g_etbcal_ram = {};
    g_dtc_ram = {};
    std::memset(g_image, 0, sizeof(g_image));
    g_ltft_dirty = g_knock_dirty = g_ltft_add_dirty = g_etbcal_dirty = g_dtc_dirty = false;
    g_nvm_now_ms = g_last_adaptive_flush_ms = 0u;
    g_adaptive_flush_asap = false;
    g_flush_stuck = false;
}
const e83::nvm::Log& e83_nvm_test_log() noexcept { return g_log; }
#endif
