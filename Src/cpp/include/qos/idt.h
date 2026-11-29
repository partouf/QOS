#pragma once

// Protected mode IDT: one gate per CPU exception (0..31). Every exception
// prints its vector, name, error code and CS:EIP and halts.
//
// Implemented in NASM (Src/include/idt.inc) for now.

// Build the gates at OFFSET_IDT and load the IDT register.
// Preserves every register.
extern "C" void IDT_INITIALISE();
