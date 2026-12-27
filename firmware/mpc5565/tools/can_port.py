#!/usr/bin/env python3
"""Porta CAN das ferramentas da E83: adaptador CYD (firmware/adaptador_can_cyd, porta /dev/...) ou SocketCAN (can0).
As duas trocam quadros de 16 bytes (struct can_frame) por send/recv/settimeout, como um socket.

Autoteste do CYD com o transceiver ligado, SEM a ECU:   can_port.py /dev/ttyUSB0
"""
import collections
import errno
import json
import socket
import struct
import subprocess
import sys
import time

FRAME = struct.Struct("=IB3x8s")
BAUD = 921600
RATES = (200000, 250000, 400000, 500000)
VERSION = b"VE83CAN1"
CONNECT_S = 4.0    # abrir a porta pode reiniciar o ESP32
REPLY_S = 1.0


class CanPortError(OSError):
    pass


class CydCan:
    def __init__(self, port, bitrate: int = 0):
        """port: objeto do pyserial. bitrate 0 = so conecta (autoteste)."""
        self.port = port
        self.timeout = None
        self.buf = b""
        self.frames = collections.deque()
        self.replies = collections.deque()
        end = time.monotonic() + CONNECT_S
        while True:
            self.port.write(b"\rC\rV\r")   # o primeiro \r encerra qualquer resto de linha
            if self._until(lambda line: line.lstrip(b"\n") == VERSION, 0.5):
                break
            if time.monotonic() > end:
                raise CanPortError("o adaptador nao respondeu: e o CYD com o firmware adaptador_can_cyd?")
        # Respostas de pedidos repetidos durante o reinicio nao podem ser lidas como confirmacao de outro comando.
        while self._line(0.1) is not None:
            pass
        self.frames.clear()
        if bitrate:
            self._command(b"B%d" % bitrate, f"o adaptador nao aceita {bitrate} bit/s")
            self._command(b"O", "o adaptador nao abriu o CAN")

    def _pump(self, timeout: float) -> None:
        """Le o que houver (espera ate timeout pelo primeiro byte) e separa quadros de respostas."""
        self.port.timeout = max(timeout, 0)
        self.buf += self.port.read(max(1, getattr(self.port, "in_waiting", 0)))
        while self.buf:
            if self.buf[:1] == b"\a":
                self.replies.append(b"\a")
                self.buf = self.buf[1:]
                continue
            line, sep, rest = self.buf.partition(b"\r")
            if not sep:
                break
            self.buf = rest
            if line[:1] == b"t":
                self._frame(line)
            else:
                self.replies.append(line)

    def _line(self, timeout: float):
        """Proxima resposta, sem o '\\r' (ou o BEL sozinho); None se o tempo acabar."""
        end = time.monotonic() + timeout
        while not self.replies:
            left = end - time.monotonic()
            if left <= 0:
                return None
            self._pump(left)
        return self.replies.popleft()

    def _frame(self, line: bytes) -> None:
        try:
            can_id, dlc = int(line[1:4], 16), int(line[4:5], 16)
            data = bytes.fromhex(line[5:].decode("ascii"))
        except ValueError:
            return
        if len(line) >= 5 and dlc <= 8 and len(data) == dlc:   # linha corrompida: descarta, o crc de cima resolve
            self.frames.append(FRAME.pack(can_id, dlc, data))

    def _until(self, match, timeout: float) -> bool:
        end = time.monotonic() + timeout
        while (left := end - time.monotonic()) > 0:
            line = self._line(left)
            if line is not None and match(line):
                return True
        return False

    def _command(self, cmd: bytes, what: str) -> None:
        self.port.write(cmd + b"\r")
        if self._line(REPLY_S) != b"":
            raise CanPortError(what)

    def settimeout(self, timeout) -> None:
        self.timeout = timeout

    def send(self, frame: bytes) -> int:
        can_id, dlc, data = FRAME.unpack(frame)
        self.port.write(b"t%03X%d%s\r" % (can_id, dlc, data[:dlc].hex().upper().encode()))
        reply = self._line(REPLY_S)
        if reply == b"\a":
            raise OSError(errno.ENOBUFS, "fila do adaptador cheia: ninguem confirma os quadros no barramento")
        if reply != b"z":
            raise CanPortError(f"o adaptador respondeu {reply!r} ao envio (reiniciou ou foi desligado?)")
        return len(frame)

    def recv(self, _n: int) -> bytes:
        end = time.monotonic() + (3600.0 if self.timeout is None else self.timeout)
        while not self.frames:
            left = end - time.monotonic()
            if left <= 0:
                raise TimeoutError
            self._pump(left)
        return self.frames.popleft()

    def self_test(self) -> dict:
        self.port.write(b"A\r")
        line = self._line(5.0)
        if line is None or len(line) != 1 + len(RATES) or line[:1] != b"A":
            raise CanPortError(f"autoteste sem resposta valida: {line!r}")
        return {rate: line[1 + i:2 + i] == b"1" for i, rate in enumerate(RATES)}

    def pins(self) -> str:
        self.port.write(b"P\r")
        line = self._line(3.0)
        if line is None or len(line) != 11 or line[:1] != b"P" or set(line[1:]) - set(b"01"):
            raise CanPortError(f"diagnostico sem resposta valida: {line!r}")
        return line[1:].decode()

    def light(self, level: int) -> None:
        self._command(b"L%d" % level, "o adaptador nao aceitou o brilho")

    def close(self) -> None:
        try:
            self.port.write(b"C\r")   # solta o barramento e descarta quadros pendentes
            self._line(REPLY_S)
        finally:
            self.port.close()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()


def open_serial(path: str):
    try:
        import serial
    except ImportError as e:
        raise CanPortError("falta o pyserial") from e
    return serial.Serial(path, BAUD, timeout=1.0, write_timeout=2.0)


def socketcan_bitrate(iface: str):
    """Taxa atual da interface; None se nao der para saber (ex.: vcan)."""
    try:
        out = subprocess.run(["ip", "-details", "-json", "link", "show", iface], capture_output=True, text=True, check=True)
        return json.loads(out.stdout)[0]["linkinfo"]["info_data"]["bittiming"]["bitrate"]
    except (OSError, subprocess.CalledProcessError, ValueError, LookupError, TypeError):
        return None


def open_can(port: str, bitrate: int, rx_id=None):
    """rx_id: no SocketCAN, filtra no kernel so esse ID."""
    if port.startswith("/"):
        ser = open_serial(port)
        try:
            return CydCan(ser, bitrate)
        except BaseException:
            ser.close()
            raise
    have = socketcan_bitrate(port)
    if have not in (None, bitrate):
        raise CanPortError(f"{port} esta a {have} bit/s e aqui sao {bitrate}. Corrigir: sudo ip link set {port} down; "
                           f"sudo ip link set {port} up type can bitrate {bitrate} restart-ms 100")
    s = socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW)
    try:
        if rx_id is not None:
            mask = socket.CAN_SFF_MASK | socket.CAN_EFF_FLAG | socket.CAN_RTR_FLAG
            s.setsockopt(socket.SOL_CAN_RAW, socket.CAN_RAW_FILTER, struct.pack("=II", rx_id, mask))
        s.bind((port,))
        s.settimeout(1.0)
    except BaseException:
        s.close()
        raise
    return s


def explain(pins: str) -> str:
    """pins: controlador; RX com TX alto/baixo, com pull-up e com pull-down; o mesmo com os pinos trocados;
    1 no fim = o RX solta no meio de um dominante."""
    direct, swapped, drops = pins[1:5], pins[5:9], pins[9] == "1"
    if pins[0] == "0":
        return "o controlador CAN do ESP32 falhou sozinho, sem depender dos fios: problema no firmware ou no chip"
    if direct == "1010":
        if drops:
            return ("os fios estao certos, mas o transceiver solta o barramento logo depois de aciona-lo: alimentacao fraca no modulo "
                    "(contato de 3,3 V ou GND, fio longo, falta de capacitor) ou CI com defeito")
        return "os fios respondem em baixa velocidade, mas nao nas taxas do CAN: conferir a terminacao e o modulo"
    if swapped == "1010":
        return "CTX e CRX estao trocados: CTX vai no GPIO22 e CRX no GPIO27"
    if direct == "1100":
        return "nada comanda o GPIO27: CRX solto, no pino errado, ou transceiver sem alimentacao (3,3 V e GND)"
    if direct == "1111":
        return ("o GPIO27 fica em nivel alto e ignora o GPIO22: CTX solto ou no pino errado (conferir se o CN1 traz o GPIO22; ele "
                "tambem esta no P3), CANH/CANL em curto, ou modulo desligado se a placa tiver pull-up no GPIO27")
    if direct == "0000":
        return "o CRX fica sempre em nivel baixo: barramento ocupado, CANH/CANL ligados a algo, ou modulo com defeito"
    return "leitura inesperada dos pinos: conferir todos os fios"


def main() -> int:
    if len(sys.argv) != 2 or not sys.argv[1].startswith("/"):
        print(__doc__, file=sys.stderr)
        return 2
    try:
        with CydCan(open_serial(sys.argv[1])) as can:
            result = can.self_test()
            pins = "" if all(result.values()) else can.pins()
    except OSError as e:
        print(f"falhou: {e}", file=sys.stderr)
        return 1
    for rate, ok in result.items():
        print(f"{rate // 1000} kbit/s: {'ok' if ok else 'FALHOU'}")
    if all(result.values()):
        print("adaptador e transceiver funcionando")
        return 0
    print(f"diagnostico ({pins}): {explain(pins)}\nA ECU tem de estar desligada do CAN neste teste.")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
