#!/usr/bin/env python3
"""UDS/GMLAN minimo sobre o ISO-TP (isotp.py). So os servicos de que o backup pela OBD precisa.

Nao traz nenhum algoritmo de seed/key: security_access recebe uma funcao key_fn(seed)->key. A tabela da GM
e dado de terceiros e fica fora deste repositorio publico. Implementacao propria, escrita a partir da norma.
"""
import time

from isotp import IsoTp, IsoTpTimeout

# Respostas negativas uteis (ISO 14229 / GMLAN)
NRC_RESPONSE_PENDING = 0x78
NRC_BUSY_REPEAT = 0x21
NRC_TIME_DELAY_NOT_EXPIRED = 0x37

NRC_NOME = {
    0x10: "rejeicao geral",
    0x11: "servico nao suportado",
    0x12: "subfuncao nao suportada",
    0x13: "tamanho de mensagem errado",
    0x22: "condicoes nao atendidas",
    0x24: "sequencia de pedidos errada",
    0x31: "fora de faixa",
    0x33: "acesso negado (seguranca)",
    0x35: "key invalida",
    0x36: "tentativas excedidas",
    0x37: "tempo de espera nao cumprido",
    0x78: "resposta pendente",
}


class UdsError(Exception):
    pass


class NegativeResponse(UdsError):
    def __init__(self, sid: int, nrc: int):
        self.sid = sid
        self.nrc = nrc
        nome = NRC_NOME.get(nrc, "desconhecido")
        super().__init__("servico 0x%02X negado: 0x%02X (%s)" % (sid, nrc, nome))


class Uds:
    def __init__(self, tp: IsoTp, timeout: float = 2.0, pending_timeout: float = 5.0, max_pending: int = 30):
        self.tp = tp
        self.timeout = timeout
        self.pending_timeout = pending_timeout
        self.max_pending = max_pending

    def request(self, sid: int, data: bytes = b"", tolerate_no_response: bool = False):
        """Envia um servico e devolve os bytes da resposta positiva DEPOIS do SID. Trata 0x78 (pendente).
        tolerate_no_response: se nada vier (servicos GM A5 que podem nao responder), devolve None em vez de erro."""
        self.tp.send(bytes([sid]) + data)
        pending = 0
        ignored = 0
        while True:
            try:
                resp = self.tp.recv(self.pending_timeout if pending else self.timeout)
            except IsoTpTimeout:
                if tolerate_no_response:
                    return None
                raise
            if not resp:
                continue
            if resp[0] == 0x7F and len(resp) >= 3 and resp[1] == sid:
                nrc = resp[2]
                if nrc in (NRC_RESPONSE_PENDING, NRC_BUSY_REPEAT) and pending < self.max_pending:
                    pending += 1
                    continue
                raise NegativeResponse(sid, nrc)
            if resp[0] == (sid + 0x40) & 0xFF:
                return resp[1:]
            # resposta de outro servico (eco atrasado ou quadro de outro modulo no barramento): ignora, com teto
            # para nao girar sem fim se houver transito constante que nao e a nossa resposta.
            ignored += 1
            if ignored > self.max_pending:
                raise UdsError("respostas fora de contexto demais para o servico 0x%02X" % sid)

    # --- atalhos ---

    def diagnostic_session(self, sub: int) -> bytes:
        return self.request(0x10, bytes([sub]))

    def tester_present(self) -> bytes:
        return self.request(0x3E, b"\x00")

    def read_data_by_id(self, did: int) -> bytes:
        return self.request(0x22, bytes([did >> 8, did & 0xFF]))

    def security_access(self, key_fn, level: int = 1, retries: int = 12, retry_wait: float = 1.0) -> bool:
        """Pede o seed (0x27 level), calcula a key com key_fn(seed) e manda (0x27 level+1).
        Devolve True se destravou agora, False se ja estava destravado. key_fn recebe e devolve bytes."""
        for _ in range(retries):
            try:
                resp = self.request(0x27, bytes([level]))
            except NegativeResponse as e:
                if e.nrc == NRC_TIME_DELAY_NOT_EXPIRED:
                    time.sleep(retry_wait)
                    continue
                raise
            seed = resp[1:]
            if not any(seed):
                return False
            key = key_fn(bytes(seed))
            self.request(0x27, bytes([level + 1]) + bytes(key))
            return True
        raise UdsError("seed sempre recusado por tempo de espera (0x37)")
