"""64-entry direct-mapped BTB with two-bit conditional predictors."""

from pymtl3 import Bits2, Bits6, Bits56, Bits64, Component, InPort, OutPort, Wire, update, update_ff, zext


class BranchPredictor(Component):
    """Cycle-accurate counterpart of ``svsrc/core/BranchPredictor.sv``.

    ``enable_dynamic`` is an elaboration-time constant corresponding to the
    SystemVerilog module's ``ENABLE_DYNAMIC`` parameter. The default is true.
    """

    def construct(s, enable_dynamic=True):
        s.rstn = InPort()
        s.predict_pc = InPort(Bits64)
        s.predicted_next_pc = OutPort(Bits64)
        s.predicted_hit = OutPort()
        s.predicted_taken = OutPort()
        s.update_valid = InPort()
        s.update_pc = InPort(Bits64)
        s.update_target = InPort(Bits64)
        s.update_actual_next_pc = InPort(Bits64)
        s.update_predicted_next_pc = InPort(Bits64)
        s.update_predicted_hit = InPort()
        s.update_conditional = InPort()
        s.update_taken = InPort()
        s.prediction_count = OutPort(Bits64)
        s.misprediction_count = OutPort(Bits64)
        s.btb_hit_count = OutPort(Bits64)

        # These are state elements, not a Python dictionary or a software cache.
        s.valid = [Wire() for _ in range(64)]
        s.tag = [Wire(Bits56) for _ in range(64)]
        s.target = [Wire(Bits64) for _ in range(64)]
        s.conditional = [Wire() for _ in range(64)]
        s.counter = [Wire(Bits2) for _ in range(64)]
        s.predict_index = Wire(Bits6)
        s.update_index = Wire(Bits6)
        s.update_matches = Wire()

        @update
        def lookup():
            s.predict_index @= s.predict_pc[2:8]
            s.update_index @= s.update_pc[2:8]
            if enable_dynamic:
                s.predicted_hit @= s.valid[s.predict_index] & (s.tag[s.predict_index] == s.predict_pc[8:64])
            else:
                s.predicted_hit @= 0
            s.predicted_taken @= s.predicted_hit & (~s.conditional[s.predict_index] | (s.counter[s.predict_index] >= 2))
            s.predicted_next_pc @= s.target[s.predict_index] if s.predicted_taken else s.predict_pc + Bits64(4)
            s.update_matches @= s.valid[s.update_index] & (s.tag[s.update_index] == s.update_pc[8:64])

        @update_ff
        def train_and_count():
            if ~s.rstn:
                s.prediction_count <<= 0
                s.misprediction_count <<= 0
                s.btb_hit_count <<= 0
                for i in range(64):
                    s.valid[i] <<= 0
                    s.tag[i] <<= 0
                    s.target[i] <<= 0
                    s.conditional[i] <<= 0
                    s.counter[i] <<= Bits2(1)
            elif s.update_valid:
                # The count inputs come from the retiring branch, rather than
                # the current combinational lookup, exactly as in the RTL.
                s.prediction_count <<= s.prediction_count + Bits64(1)
                s.misprediction_count <<= s.misprediction_count + zext(s.update_actual_next_pc != s.update_predicted_next_pc, 64)
                s.btb_hit_count <<= s.btb_hit_count + zext(s.update_predicted_hit, 64)
                if enable_dynamic:
                    s.valid[s.update_index] <<= 1
                    s.tag[s.update_index] <<= s.update_pc[8:64]
                    s.conditional[s.update_index] <<= s.update_conditional
                    if ~s.update_matches | ~s.update_conditional | s.update_taken:
                        s.target[s.update_index] <<= s.update_target
                    if s.update_matches & s.conditional[s.update_index] & s.update_conditional:
                        if s.update_taken & (s.counter[s.update_index] != 3):
                            s.counter[s.update_index] <<= s.counter[s.update_index] + Bits2(1)
                        elif ~s.update_taken & (s.counter[s.update_index] != 0):
                            s.counter[s.update_index] <<= s.counter[s.update_index] - Bits2(1)
                    else:
                        s.counter[s.update_index] <<= Bits2(1)
