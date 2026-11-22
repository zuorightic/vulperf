"""Fixed-width combinational building blocks; no host floating-point arithmetic."""
from pymtl3 import *

Bits256 = mk_bits(256)


@bitstruct
class Operand:
    sign: Bits1
    zero: Bits1
    inf: Bits1
    nan: Bits1
    snan: Bits1
    exponent: Bits32
    sig: Bits53
    raw: Bits64


@bitstruct
class Intermediate:
    direct: Bits1
    value: Bits64
    flags: Bits5
    sign: Bits1
    magnitude: Bits256
    scale: Bits32


class Decode(Component):
    def construct(s):
        s.bits = InPort(Bits64)
        s.d = InPort()
        s.out = OutPort(Operand)
        @update
        def decode():
            raw = s.bits
            if ~s.d & (s.bits[32:64] != 0xffffffff):
                raw = Bits64(0x7fc00000)
            s.out.raw @= raw if s.d else zext(raw[0:32], 64)
            if s.d:
                s.out.sign @= raw[63]
                s.out.zero @= raw[0:63] == 0
                s.out.inf @= raw[0:63] == 0x7ff0000000000000
                s.out.nan @= (raw[52:63] == 0x7ff) & (raw[0:52] != 0)
                s.out.snan @= s.out.nan & ~raw[51]
                s.out.exponent @= Bits32(-1022) if raw[52:63] == 0 else zext(raw[52:63], 32) - Bits32(1023)
                s.out.sig @= concat(raw[52:63] != 0, raw[0:52])
            else:
                s.out.sign @= raw[31]
                s.out.zero @= raw[0:31] == 0
                s.out.inf @= raw[0:31] == 0x7f800000
                s.out.nan @= (raw[23:31] == 0xff) & (raw[0:23] != 0)
                s.out.snan @= s.out.nan & ~raw[22]
                s.out.exponent @= Bits32(-126) if raw[23:31] == 0 else zext(raw[23:31], 32) - Bits32(127)
                s.out.sig @= zext(concat(raw[23:31] != 0, raw[0:23]), 53)


class RightJam(Component):
    def construct(s):
        s.x = InPort(Bits256)
        s.amount = InPort(Bits32)
        s.out = OutPort(Bits256)
        @update
        def jam():
            y = Bits256(0) if s.amount >= 256 else s.x >> zext(s.amount, 256)
            sticky = (s.x != 0) if s.amount >= 256 else ((s.x << zext(Bits32(256) - s.amount, 256)) != 0)
            if s.amount == 0:
                sticky = Bits1(0)
            s.out @= y | zext(sticky, 256)
