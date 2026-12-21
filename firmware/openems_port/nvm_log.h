// Log de registros da NVM da E83 sobre dois blocos de Flash com troca A/B (mpc5565/nvm_layout.h). Camada pura:
// nao toca registrador; fala com a Flash pelas quatro funcoes e83_nvm_port_* (o driver do alvo ou a Flash falsa do
// teste de host). Testada no host contra uma Flash falsa com queda de energia injetada (test_nvm_log.cpp).
//
// Regras da Flash que o log respeita (MPC5565 RM 13.4.2.3/13.4.2.4):
//   - programar so leva bits de 1 a 0, em doublewords inteiros (ECC de 64 bits), ate 4 por sequencia, todos na
//     mesma pagina de 32 B; um doubleword ja programado nunca e programado de novo;
//   - apagar e por bloco e demora (ate 5 s): e83_nvm_port_erase_start + polls, nunca bloqueante aqui;
//   - durante o apagamento nenhuma leitura da particao: read() responde Busy.
//
// Formato de um bloco (offsets relativos ao bloco):
//   0   cabecalho {E83N, geracao, tamanho do bloco, CRC}   programado quando a compactacao comeca
//   32  commit    {CMIT, geracao}                          programado depois de copiar tudo: bloco valido
//   64  registros, um atras do outro: cabecalho de 16 B {tag|id|len, seq, CRC dos dados, CRC do cabecalho} e os
//       dados completados com 0xFF ate o doubleword. O cabecalho vai antes dos dados.
// Leitura: vale o bloco com commit e maior geracao; nele, o registro valido de maior seq de cada id. Um registro
// com dados ruins (gravacao interrompida) e pulado pelo tamanho do cabecalho; um cabecalho ilegivel encerra a
// varredura e marca o bloco cheio (nada mais e anexado depois dele), o que pede compactacao.
// Compactacao: apaga o outro bloco, grava o cabecalho com geracao + 1, copia o ultimo registro de cada id (com a
// mesma seq) e so entao grava o commit. Uma queda no meio deixa o bloco antigo valido.
#pragma once
#include <cstdint>

extern "C" {
// Offsets relativos ao inicio do bloco A; o bloco B comeca em block_size.
// read: false se algum doubleword tiver erro de ECC nao corrigivel (ou a Flash estiver ocupada).
bool e83_nvm_port_read(uint32_t off, void* dst, uint32_t len) noexcept;
// program: 8..32 B, multiplo de 8, alinhado a 8, sem cruzar uma pagina de 32 B. So retorna no fim (PEG lido).
bool e83_nvm_port_program(uint32_t off, const void* src, uint32_t len) noexcept;
// erase_start: comeca a apagar o bloco blk (0 = A, 1 = B). erase_poll: 0 ocupado, 1 terminou bem, -1 falhou.
bool e83_nvm_port_erase_start(uint8_t blk) noexcept;
int8_t e83_nvm_port_erase_poll() noexcept;
// true se apagar e possivel agora (no alvo: PLL travado e portao E83_NVM_ERASE_VERIFIED). O log nao usa; a cola
// (nvm_e83.cpp) usa para nao anunciar trabalho que nao pode fazer.
bool e83_nvm_port_erase_enabled() noexcept;
}

namespace e83::nvm {

constexpr uint32_t kDw = 8u;
constexpr uint32_t kPage = 32u;
constexpr uint8_t kMaxIds = 16u;
constexpr uint16_t kMaxLen = 1024u;
constexpr uint32_t kBlockHdrOff = 0u;
constexpr uint32_t kCommitOff = 32u;
constexpr uint32_t kFirstRecOff = 64u;
constexpr uint32_t kRecHdrBytes = 16u;
constexpr uint32_t kBlockMagic = 0x4538334Eu;   // 'E83N' (byte 1 != 0x5A: nao parece RCHW para o BAM)
constexpr uint32_t kCommitMagic = 0x434D4954u;  // 'CMIT'
constexpr uint8_t kRecTag = 0x52u;              // 'R'

constexpr uint32_t round_dw(uint32_t n) noexcept { return (n + kDw - 1u) & ~(kDw - 1u); }
constexpr uint32_t record_bytes(uint16_t len) noexcept { return kRecHdrBytes + round_dw(len); }

enum class Status : uint8_t {
    Ok,
    Busy,      // apagamento ou copia da compactacao em andamento: tentar de novo depois
    NoSpace,   // bloco ativo sem espaco (ou sem bloco valido): compactacao pedida, chamar service()
    Missing,   // id sem registro valido, ou gravado com menos bytes que os pedidos
    BadArg,
    Error,     // falha de programa, leitura ou conferencia
};

class Log {
public:
    // block_size: tamanho de cada bloco; reserve: abaixo desse espaco livre a compactacao e pedida.
    // constexpr: um Log global e inicializado como constante (sem construtor no .init_array).
    constexpr Log(uint32_t block_size, uint32_t reserve) noexcept
        : bsize_(block_size), reserve_(reserve), active_(-1), full_(true), want_compact_(false), phase_(Phase::Idle),
          target_(0u), copy_id_(0u), gen_(0u), max_gen_(0u), wr_(0u), copy_wr_(0u), next_seq_(1u), erase_count_(0u),
          erase_fail_(0u), lost_(0u), idx_{}, new_idx_{}, buf_{} {}

    void mount() noexcept;
    // Le os primeiros len bytes do ultimo registro de id (len <= tamanho gravado; o CRC e conferido sobre o registro
    // inteiro). O OpenEMS le prefixos: ui_protocol_pages.cpp le so a versao de layout da pagina 0.
    Status read(uint8_t id, void* dst, uint16_t len) noexcept;
    Status append(uint8_t id, const void* src, uint16_t len) noexcept;
    // Avanca a compactacao. allow_erase = false so impede comecar um apagamento novo; um em curso continua.
    void service(bool allow_erase) noexcept;

    bool erasing() const noexcept { return phase_ == Phase::Erasing; }
    bool compacting() const noexcept { return phase_ != Phase::Idle; }   // apagamento ou copia em curso
    bool needs_service() const noexcept { return want_compact_ || phase_ != Phase::Idle; }
    bool has(uint8_t id) const noexcept { return id < kMaxIds && idx_[id].off != 0u; }
    int8_t active_block() const noexcept { return active_; }
    uint32_t generation() const noexcept { return gen_; }
    uint32_t free_bytes() const noexcept;
    uint32_t erase_count() const noexcept { return erase_count_; }
    uint32_t erase_failures() const noexcept { return erase_fail_; }
    uint32_t lost_records() const noexcept { return lost_; }

private:
    struct Entry {
        uint32_t off;   // 0 = sem registro
        uint32_t seq;
        uint32_t crc;
        uint16_t len;
    };
    enum class Phase : uint8_t { Idle, Erasing, Copy };

    uint32_t base(uint8_t blk) const noexcept { return static_cast<uint32_t>(blk) * bsize_; }
    bool program_bytes(uint32_t off, const uint8_t* src, uint32_t len) noexcept;
    bool write_record(uint8_t blk, uint32_t at, uint8_t id, uint32_t seq, const uint8_t* data, uint16_t len,
                      uint32_t crc) noexcept;
    bool data_crc(uint32_t off, uint16_t len, uint32_t* crc) noexcept;
    bool read_data(uint32_t off, uint8_t* dst, uint16_t len, uint16_t want, uint32_t crc) noexcept;
    uint8_t block_state(uint8_t blk, uint32_t* gen) noexcept;   // 0 invalido, 1 so cabecalho, 2 com commit
    bool block_blank(uint8_t blk) noexcept;
    bool write_block_header(uint8_t blk, uint32_t gen) noexcept;
    bool write_commit(uint8_t blk, uint32_t gen) noexcept;
    void scan_active() noexcept;
    void abort_compaction() noexcept;
    void request_if_low() noexcept;

    uint32_t bsize_;
    uint32_t reserve_;
    int8_t active_;
    bool full_;
    bool want_compact_;
    Phase phase_;
    uint8_t target_;
    uint8_t copy_id_;
    uint32_t gen_;
    uint32_t max_gen_;
    uint32_t wr_;
    uint32_t copy_wr_;
    uint32_t next_seq_;
    uint32_t erase_count_;
    uint32_t erase_fail_;
    uint32_t lost_;
    Entry idx_[kMaxIds];
    Entry new_idx_[kMaxIds];
    uint8_t buf_[kMaxLen];
};

}  // namespace e83::nvm
