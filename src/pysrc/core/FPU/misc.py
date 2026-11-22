from pymtl3 import *

Bits256 = mk_bits(256)
from .common import Operand, Intermediate


class Misc(Component):
    def construct(s):
        s.a = InPort(Operand)
        s.b = InPort(Operand)
        s.op = InPort(Bits5)
        s.f3 = InPort(Bits3)
        s.rs1 = InPort(Bits64)
        s.d = InPort()
        s.out = OutPort(Intermediate)
        @update
        def compute():
            zs = Bits1(0)
            choose_a = Bits1(0)
            ra = s.a.raw
            rb = s.b.raw
            mask = Bits64(0x8000000000000000) if s.d else Bits64(0x80000000)
            ma = ra & ~mask
            mb = rb & ~mask
            eq = (s.a.zero & s.b.zero) | (ra == rb)
            lt = ~(s.a.zero & s.b.zero) & (s.a.sign if s.a.sign != s.b.sign else ((ma > mb) if s.a.sign else (ma < mb)))
            chosen = s.b.sign if s.f3 == 0 else (~s.b.sign if s.f3 == 1 else (s.a.sign ^ s.b.sign))
            cls = Bits6(0)
            if s.a.inf:
                cls = Bits6(0) if s.a.sign else Bits6(7)
            elif s.a.nan:
                cls = Bits6(8) if s.a.snan else Bits6(9)
            elif s.a.zero:
                cls = Bits6(3) if s.a.sign else Bits6(4)
            elif (ra[52:63] == 0) if s.d else (ra[23:31] == 0):
                cls = Bits6(2) if s.a.sign else Bits6(5)
            else:
                cls = Bits6(1) if s.a.sign else Bits6(6)
            nan = Bits64(0x7ff8000000000000) if s.d else Bits64(0xffffffff7fc00000)
            value = nan
            flags = Bits5(16)
            if s.op == 4:
                value = ma | (mask if chosen else Bits64(0))
                if ~s.d:
                    value = concat(Bits32(0xffffffff), value[0:32])
                flags = Bits5(0)
            elif s.op == 5:
                flags = Bits5(16) if s.a.snan | s.b.snan else Bits5(0)
                if s.a.nan & s.b.nan:
                    value = nan
                elif s.a.nan:
                    value = rb
                elif s.b.nan:
                    value = ra
                elif s.a.zero & s.b.zero:
                    zs = (s.a.sign & s.b.sign) if s.f3 == 1 else (s.a.sign | s.b.sign)
                    value = concat(zs, Bits63(0)) if s.d else concat(Bits32(0xffffffff), zs, Bits31(0))
                else:
                    choose_a = (~lt & ~eq) if s.f3 == 1 else lt
                    value = ra if choose_a else rb
                if ~s.d:
                    value = concat(Bits32(0xffffffff), value[0:32])
            elif s.op == 20:
                if s.a.nan | s.b.nan:
                    value = Bits64(0)
                    flags = Bits5(16) if (s.f3 != 2) | s.a.snan | s.b.snan else Bits5(0)
                else:
                    value = zext(eq if s.f3 == 2 else (lt if s.f3 == 1 else (lt | eq)), 64)
                    flags = Bits5(0)
            elif s.op == 28:
                value = (Bits64(1) << zext(cls, 64)) if s.f3 == 1 else (s.rs1 if s.d else sext(s.rs1[0:32], 64))
                flags = Bits5(0)
            elif s.op == 30:
                value = s.rs1 if s.d else concat(Bits32(0xffffffff), s.rs1[0:32])
                flags = Bits5(0)
            s.out @= Intermediate(Bits1(1), value, flags, Bits1(0), Bits256(0), Bits32(0))
