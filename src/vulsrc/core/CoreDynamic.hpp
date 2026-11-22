#pragma once

#include <defhelper.hpp>

#include "header.hpp"
#include "Core.hpp"

INTERFACE() {
    PARAMETER(RESET_PC, 0);
    REQUEST(ifetch, ARG(uint64_t) addr, RESP(uint32_t) inst);
    REQUEST(dmem, handshake=1,
        ARG(uint64_t) addr,
        ARG(bool) write,
        ARG(uint64_t) wdata,
        ARG(uint8_t) wmask,
        RESP(uint64_t) rdata);
}

CHILD_INSTANCE(Core, core,
    PARAM(RESET_PC)=RESET_PC,
    PARAM(ENABLE_BRANCH_PREDICTOR)=1);

CONNECT_CR_R(core, ifetch, ifetch);
CONNECT_CR_R(core, dmem, dmem);

USE_CHILD_QUERY(core, status, core_status, CoreStatus);
USE_CHILD_QUERY(core, registers, core_registers, CoreRegisterFile);
USE_CHILD_QUERY(core, float_registers, core_float_registers, CoreFloatRegisterFile);
USE_CHILD_QUERY(core, branch_stats, core_branch_stats, BranchPredictorStats);

QUERY(status, CoreStatus) {
    return core_status();
}

QUERY(registers, CoreRegisterFile) {
    return core_registers();
}

QUERY(float_registers, CoreFloatRegisterFile) {
    return core_float_registers();
}

QUERY(branch_stats, BranchPredictorStats) {
    return core_branch_stats();
}
