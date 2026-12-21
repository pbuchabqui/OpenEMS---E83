// Log de registros da NVM da E83: ver nvm_log.h.
#include "nvm_log.h"

#include "hal/crc32.h"

namespace e83::nvm {
namespace {

uint32_t crc_begin() noexcept { return 0xFFFFFFFFu; }
uint32_t crc_feed(uint32_t c, const uint8_t* p, uint32_t n) noexcept {
    for (uint32_t i = 0u; i < n; ++i) { c = (c >> 8u) ^ ems::hal::kCrc32Table.t[(c ^ p[i]) & 0xFFu]; }
    return c;
}
uint32_t crc_end(uint32_t c) noexcept { return ~c; }
uint32_t crc_of(const uint8_t* p, uint32_t n) noexcept { return crc_end(crc_feed(crc_begin(), p, n)); }

void put32(uint8_t* p, uint32_t v) noexcept { __builtin_memcpy(p, &v, 4u); }
uint32_t get32(const uint8_t* p) noexcept { uint32_t v; __builtin_memcpy(&v, p, 4u); return v; }

bool all_ff(const uint8_t* p, uint32_t n) noexcept {
    for (uint32_t i = 0u; i < n; ++i) { if (p[i] != 0xFFu) { return false; } }
    return true;
}

}  // namespace

Log::Log(uint32_t block_size, uint32_t reserve) noexcept
    : bsize_(block_size), reserve_(reserve), active_(-1), full_(true), want_compact_(false), phase_(Phase::Idle),
      target_(0u), copy_id_(0u), gen_(0u), max_gen_(0u), wr_(0u), copy_wr_(0u), next_seq_(1u), erase_count_(0u),
      erase_fail_(0u), lost_(0u), idx_{}, new_idx_{}, buf_{} {}

uint32_t Log::free_bytes() const noexcept { return (active_ < 0 || full_) ? 0u : bsize_ - wr_; }

// Programa len bytes (multiplo de 8) em pedacos que nao cruzam pagina de 32 B, e le cada pedaco de volta: um
// programa que responde bem mas deixa o doubleword errado (ou ilegivel) conta como falha.
bool Log::program_bytes(uint32_t off, const uint8_t* src, uint32_t len) noexcept {
    uint8_t back[kPage];
    while (len != 0u) {
        uint32_t n = kPage - (off % kPage);
        if (n > len) { n = len; }
        if (!e83_nvm_port_program(off, src, n) || !e83_nvm_port_read(off, back, n)) { return false; }
        for (uint32_t i = 0u; i < n; ++i) { if (back[i] != src[i]) { return false; } }
        off += n; src += n; len -= n;
    }
    return true;
}

// Cabecalho primeiro, depois os dados (completados com 0xFF ate o doubleword); program_bytes confere cada pedaco.
bool Log::write_record(uint8_t blk, uint32_t at, uint8_t id, uint32_t seq, const uint8_t* data, uint16_t len,
                       uint32_t crc) noexcept {
    uint8_t hdr[kRecHdrBytes];
    put32(hdr + 0, (static_cast<uint32_t>(kRecTag) << 24u) | (static_cast<uint32_t>(id) << 16u) | len);
    put32(hdr + 4, seq);
    put32(hdr + 8, crc);
    put32(hdr + 12, crc_of(hdr, 12u));
    const uint32_t off = base(blk) + at;
    if (!program_bytes(off, hdr, kRecHdrBytes)) { return false; }
    const uint32_t full = len & ~(kDw - 1u);
    if (full != 0u && !program_bytes(off + kRecHdrBytes, data, full)) { return false; }
    if (full != len) {
        uint8_t tail[kDw];
        for (uint32_t i = 0u; i < kDw; ++i) { tail[i] = (full + i < len) ? data[full + i] : 0xFFu; }
        if (!program_bytes(off + kRecHdrBytes + full, tail, kDw)) { return false; }
    }
    return true;
}

bool Log::data_crc(uint32_t off, uint16_t len, uint32_t* crc) noexcept {
    uint8_t chunk[kPage];
    uint32_t c = crc_begin();
    for (uint32_t done = 0u; done < len;) {
        uint32_t n = len - done;
        if (n > kPage) { n = kPage; }
        if (!e83_nvm_port_read(off + done, chunk, round_dw(n))) { return false; }
        c = crc_feed(c, chunk, n);
        done += n;
    }
    *crc = crc_end(c);
    return true;
}

// Le o registro inteiro (len) para conferir o CRC e copia so os primeiros want bytes.
bool Log::read_data(uint32_t off, uint8_t* dst, uint16_t len, uint16_t want, uint32_t crc) noexcept {
    uint8_t chunk[kPage];
    uint32_t c = crc_begin();
    for (uint32_t done = 0u; done < len;) {
        uint32_t n = len - done;
        if (n > kPage) { n = kPage; }
        if (!e83_nvm_port_read(off + done, chunk, round_dw(n))) { return false; }
        c = crc_feed(c, chunk, n);
        for (uint32_t i = 0u; i < n && done + i < want; ++i) { dst[done + i] = chunk[i]; }
        done += n;
    }
    return crc_end(c) == crc;
}

uint8_t Log::block_state(uint8_t blk, uint32_t* gen) noexcept {
    uint8_t h[16];
    if (!e83_nvm_port_read(base(blk) + kBlockHdrOff, h, 16u)) { return 0u; }
    if (get32(h) != kBlockMagic || get32(h + 8) != bsize_ || get32(h + 12) != crc_of(h, 12u)) { return 0u; }
    *gen = get32(h + 4);
    uint8_t c[8];
    if (!e83_nvm_port_read(base(blk) + kCommitOff, c, 8u)) { return 1u; }
    return (get32(c) == kCommitMagic && get32(c + 4) == *gen) ? 2u : 1u;
}

bool Log::block_blank(uint8_t blk) noexcept {
    uint8_t chunk[kPage];
    for (uint32_t off = 0u; off < bsize_; off += kPage) {
        if (!e83_nvm_port_read(base(blk) + off, chunk, kPage) || !all_ff(chunk, kPage)) { return false; }
    }
    return true;
}

bool Log::write_block_header(uint8_t blk, uint32_t gen) noexcept {
    uint8_t h[16];
    put32(h + 0, kBlockMagic);
    put32(h + 4, gen);
    put32(h + 8, bsize_);
    put32(h + 12, crc_of(h, 12u));
    return program_bytes(base(blk) + kBlockHdrOff, h, 16u);
}

bool Log::write_commit(uint8_t blk, uint32_t gen) noexcept {
    uint8_t c[8];
    put32(c + 0, kCommitMagic);
    put32(c + 4, gen);
    return program_bytes(base(blk) + kCommitOff, c, 8u);
}

void Log::scan_active() noexcept {
    for (Entry& e : idx_) { e = Entry{}; }
    full_ = false;
    // Depois de um cabecalho ruim (gravacao interrompida ou ECC), o tamanho nao e confiavel: o bloco fica cheio
    // (nada mais e anexado nele) e a varredura continua so para ler, procurando cabecalhos validos a cada
    // doubleword ate o fim do bloco, para nao perder os registros bons que vem depois.
    uint32_t off = kFirstRecOff;
    uint32_t end = 0u;
    const uint32_t b = base(static_cast<uint8_t>(active_));
    while (off + kRecHdrBytes <= bsize_) {
        uint8_t h[kRecHdrBytes];
        if (!e83_nvm_port_read(b + off, h, kRecHdrBytes)) { full_ = true; off += kDw; continue; }
        if (!full_ && all_ff(h, kRecHdrBytes)) { end = off; break; }   // fim do log
        const uint32_t w0 = get32(h);
        const uint8_t id = static_cast<uint8_t>(w0 >> 16u);
        const uint16_t len = static_cast<uint16_t>(w0);
        if ((w0 >> 24u) != kRecTag || get32(h + 12) != crc_of(h, 12u) || id >= kMaxIds || len == 0u ||
            len > kMaxLen || off + record_bytes(len) > bsize_) {
            full_ = true;
            off += kDw;
            continue;
        }
        const uint32_t seq = get32(h + 4);
        const uint32_t crc = get32(h + 8);
        if (seq >= next_seq_) { next_seq_ = seq + 1u; }
        uint32_t got = 0u;
        if (data_crc(b + off + kRecHdrBytes, len, &got) && got == crc) {
            if (idx_[id].off == 0u || seq >= idx_[id].seq) { idx_[id] = Entry{off, seq, crc, len}; }
        }
        off += record_bytes(len);
    }
    if (end == 0u) { full_ = true; }   // chegou ao fim do bloco sem achar espaco livre
    wr_ = full_ ? bsize_ : end;
}

void Log::request_if_low() noexcept {
    if (active_ < 0 || full_ || bsize_ - wr_ < reserve_) { want_compact_ = true; }
}

void Log::mount() noexcept {
    active_ = -1;
    full_ = true;
    want_compact_ = false;
    phase_ = Phase::Idle;
    gen_ = 0u;
    max_gen_ = 0u;
    wr_ = 0u;
    next_seq_ = 1u;
    for (Entry& e : idx_) { e = Entry{}; }
    uint32_t g[2] = {0u, 0u};
    uint8_t st[2] = {block_state(0u, &g[0]), block_state(1u, &g[1])};
    for (uint8_t b = 0u; b < 2u; ++b) {
        if (st[b] != 0u && g[b] > max_gen_) { max_gen_ = g[b]; }
        if (st[b] == 2u && (active_ < 0 || g[b] > gen_)) { active_ = static_cast<int8_t>(b); gen_ = g[b]; }
    }
    if (active_ < 0) {
        // Nenhum bloco valido. Flash virgem: formata o A ja (dois programas curtos); senao, compactacao vazia.
        if (st[0] == 0u && st[1] == 0u && block_blank(0u)) {
            const uint32_t ng = max_gen_ + 1u;
            if (write_block_header(0u, ng) && write_commit(0u, ng)) {
                max_gen_ = ng;
                active_ = 0;
                gen_ = ng;
            }
        }
    }
    if (active_ >= 0) { scan_active(); }
    request_if_low();
}

Status Log::read(uint8_t id, void* dst, uint16_t len) noexcept {
    if (id >= kMaxIds || dst == nullptr || len == 0u) { return Status::BadArg; }
    if (phase_ == Phase::Erasing) { return Status::Busy; }
    const Entry& e = idx_[id];
    if (active_ < 0 || e.off == 0u || len > e.len) { return Status::Missing; }
    const uint32_t off = base(static_cast<uint8_t>(active_)) + e.off + kRecHdrBytes;
    return read_data(off, static_cast<uint8_t*>(dst), e.len, len, e.crc) ? Status::Ok : Status::Error;
}

Status Log::append(uint8_t id, const void* src, uint16_t len) noexcept {
    if (id >= kMaxIds || src == nullptr || len == 0u || len > kMaxLen) { return Status::BadArg; }
    if (phase_ != Phase::Idle) { return Status::Busy; }
    if (active_ < 0) { want_compact_ = true; return Status::NoSpace; }
    const uint8_t* data = static_cast<const uint8_t*>(src);
    const uint32_t crc = crc_of(data, len);
    const Entry& cur = idx_[id];
    if (cur.off != 0u && cur.len == len && cur.crc == crc) {
        // Igual ao ultimo registro: nao gasta Flash.
        if (read_data(base(static_cast<uint8_t>(active_)) + cur.off + kRecHdrBytes, buf_, len, len, crc)) {
            bool same = true;
            for (uint16_t i = 0u; i < len; ++i) { if (buf_[i] != data[i]) { same = false; break; } }
            if (same) { return Status::Ok; }
        }
    }
    const uint32_t need = record_bytes(len);
    if (full_ || wr_ + need > bsize_) { want_compact_ = true; return Status::NoSpace; }
    const uint32_t at = wr_;
    const uint32_t seq = next_seq_++;
    wr_ += need;   // o espaco e gasto mesmo se a gravacao falhar: nunca se programa por cima
    if (!write_record(static_cast<uint8_t>(active_), at, id, seq, data, len, crc)) {
        full_ = true;   // estado do cabecalho incerto: nada mais neste bloco
        want_compact_ = true;
        return Status::Error;
    }
    idx_[id] = Entry{at, seq, crc, len};
    request_if_low();
    return Status::Ok;
}

void Log::abort_compaction() noexcept {
    phase_ = Phase::Idle;   // want_compact_ continua: a proxima tentativa apaga o alvo de novo
    ++erase_fail_;
}

void Log::service(bool allow_erase) noexcept {
    switch (phase_) {
    case Phase::Idle:
        if (!want_compact_ || !allow_erase) { return; }
        target_ = (active_ < 0) ? static_cast<uint8_t>(erase_fail_ & 1u) : static_cast<uint8_t>(active_ ^ 1);
        if (!e83_nvm_port_erase_start(target_)) { ++erase_fail_; return; }
        ++erase_count_;
        phase_ = Phase::Erasing;
        return;
    case Phase::Erasing: {
        const int8_t r = e83_nvm_port_erase_poll();
        if (r == 0) { return; }
        if (r < 0) { abort_compaction(); return; }
        const uint32_t ng = max_gen_ + 1u;
        if (!write_block_header(target_, ng)) { abort_compaction(); return; }
        max_gen_ = ng;
        for (Entry& e : new_idx_) { e = Entry{}; }
        copy_id_ = 0u;
        copy_wr_ = kFirstRecOff;
        phase_ = Phase::Copy;
        return;
    }
    case Phase::Copy: {
        // Um registro por chamada: o tempo de cada chamada fica limitado.
        while (copy_id_ < kMaxIds && idx_[copy_id_].off == 0u) { ++copy_id_; }
        if (copy_id_ < kMaxIds) {
            const uint8_t id = copy_id_++;
            const Entry& e = idx_[id];
            const uint32_t src = base(static_cast<uint8_t>(active_)) + e.off + kRecHdrBytes;
            if (!read_data(src, buf_, e.len, e.len, e.crc)) { ++lost_; return; }   // ja estava corrompido: perdido
            if (!write_record(target_, copy_wr_, id, e.seq, buf_, e.len, e.crc)) { abort_compaction(); return; }
            new_idx_[id] = Entry{copy_wr_, e.seq, e.crc, e.len};
            copy_wr_ += record_bytes(e.len);
            return;
        }
        if (!write_commit(target_, max_gen_)) { abort_compaction(); return; }
        active_ = static_cast<int8_t>(target_);
        gen_ = max_gen_;
        wr_ = copy_wr_;
        full_ = false;
        for (uint8_t i = 0u; i < kMaxIds; ++i) { idx_[i] = new_idx_[i]; }
        want_compact_ = false;   // mesmo abaixo da reserva: compactar de novo nao liberaria mais
        phase_ = Phase::Idle;
        return;
    }
    }
}

}  // namespace e83::nvm
