// IR / lowering module (P1 shell) — stub translation unit.
//
// Nothing is defined here yet. The bilingual lowering implementations
// (cnProgramToAster, cnBuildRegistry and the whole lowering region) still
// live in src/aster.cpp as file-local `static` functions; P2 moves them
// here, drops the `static`s, and wires this file into the build
// (CMakeLists.txt + the g++ command). Until then this file exists only so
// the module has a home and the entry-point declaration in ir.h has a
// translation unit to land in.
#include "ir/ir.h"
