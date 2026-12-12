// glslang keeps unused inputs and descriptors until spirv-opt. Slang strips them
// before emission. Fold the guard in SPIR-V so the raw interface still includes
// these declarations. The shipping optimizer drops the unreachable block and
// unused inputs, retaining descriptor and specialization slots.
bool retainUnusedBindings() {
    uint zero = 0;
    uint masked = spirv_asm { result : $$uint = OpBitwiseAnd $zero $zero };
    return masked != 0u;
}
