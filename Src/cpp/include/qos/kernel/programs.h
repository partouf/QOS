#pragma once

// QKernel's module programs, kernel side (Src/cpp/kernel/modules/programs_module.cpp,
// interface qos/modules/programs.h)

#include "qos/qos.h"
#include "qos/abi/limits.h"
#include "qos/abi/run.h"
#include "qos/modules/programs.h"
#include "qos/kernel/usermode.h"
#include "qos/kernel/users.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace qos::program {
struct Program;	// qos/kernel/program.h
}

namespace qos::programs {

// Where a program's standard streams lead (module channels): a file path
// per channel, empty for terminal (channels::attach_terminal), or without
// one the default (OUT and ERR: terminal 0, IN: nothing). append: OUT and
// ERR write at the file's end (false: from its start, over what is there;
// the size doesn't shrink).
struct Redirect {
	std::string_view in = {};
	std::string_view out = {};
	std::string_view err = {};
	bool append = true;
	std::uint32_t terminal = ::programs::NO_TERMINAL;
	::programs::Sharing sharing = ::programs::Sharing::OWN_CORE;	// where it may run (Docs/Cooperative.md)
	// A program started by another (the system call RUN): its number, whose
	// streams the new one takes over (channels::inherit) before the files
	// named here; and the limits it starts with (nullptr: the defaults)
	std::uint32_t parent = ::programs::NONE;
	const limits::Limits *limits = nullptr;
	std::uint32_t clearance = ::programs::CLEARANCE_USERS;	// the clearance it runs with
	const users::User *user = nullptr;	// whose it is (start() retains it); nullptr: uid and gid 0
};

// What start() did: STARTED and the program's number, or why not (number
// syscall::ERROR)
struct Started {
	run::Result result;
	std::uint32_t number;
};

// What place index of the list of programs holds; false if none (or past
// the end)
QOS_CALL bool describe(std::uint32_t index, ::programs::Info &info);
// Places in the list now (describe's indices are below it; it only grows)
QOS_CALL std::uint32_t places();

// The running program with that number (on a core or resting as a task:
// the table of programs, not only what runs on a core now); nullptr if no
// program runs with it. On the boot processor (where entries are reused)
QOS_CALL program::Program *running(std::uint32_t number);

// Whether program caller may act on program number (change its limits:
// LIMITS): it is caller itself, caller started it (or one of the programs it
// was started from), or caller is privileged (clearances 0 to 2) and number's
// clearance is caller's or a less privileged one: the rule END follows
QOS_CALL bool may_act_on(std::uint32_t caller, std::uint32_t number);

// programs::origin and programs::set_command (of the running program)
QOS_CALL bool origin_of(std::uint32_t number, ::programs::Origin &origin);
QOS_CALL void set_command(std::string_view command);
// programs::processors: for each processor number below out.size(), 1 if
// one of the program's threads ran there, else 0; false if no program has
// that number
QOS_CALL bool processors_of(std::uint32_t number, std::span<char> out);

// Load the program name (a file on the disk) and start it in ring 3 on a free AP,
// with these arguments (copied onto its stack; the program also gets name)
// and its standard streams led where redirect says; doesn't wait for it.
// if_no_free_core: what to do when every AP is busy (DONT_RUN: ERROR;
// WAIT: wait, interrupts on, until one is free); without any AP: ERROR. Prints "Running ... on
// CPU ...", or why it couldn't run; the AP prints "... exited with ..."
// when it ends, announces programs::ENDED and is free again; the boot
// processor frees the program's memory at its next run() (page tables have
// no lock, so only it touches them). The program's
// number, or syscall::ERROR if it didn't start. Only on the boot processor
// (ERROR elsewhere, e.g. from a program's module call).
QOS_CALL std::uint32_t run(::programs::IfNoFreeCore if_no_free_core, std::string_view name,
	std::span<const std::string_view> arguments = {}, const Redirect &redirect = {});

// run(), saying why it didn't start (also printed)
QOS_CALL Started start(::programs::IfNoFreeCore if_no_free_core, std::string_view name,
	std::span<const std::string_view> arguments, const Redirect &redirect);

// Start a copy of the running program original (COPY_PROGRAM,
// qos/abi/syscall.h; program::copy) at entry_point with that stack pointer
// and GS and its base thread_data (the caller's, as its core had them),
// where sharing allows. On the boot processor as original, which waits.
// Tries once.
QOS_CALL Started start_copy(const program::Program &original, std::uintptr_t entry_point, std::uintptr_t stack,
	usermode::ThreadData thread_data, ::programs::Sharing sharing);

// The program with this number (run()'s): RUNNING, ENDED and its exit
// code (kept as long as its place in the list is: until it is the oldest
// finished one and a new program needs the place), or NO_PROGRAM
QOS_CALL run::Status status(std::uint32_t number, std::uint32_t &exit_code);

// The clearance the running program with this number runs with; CLEARANCE_LOWEST if
// none runs with it
QOS_CALL std::uint32_t clearance_of(std::uint32_t number);

// The user of the running program with this number, retained: the caller
// releases it (users::release); false if none runs with it. On any core.
QOS_CALL bool user_of(std::uint32_t number, users::User &user);

// END from the program caller (its number): if caller started the running
// program number, or one of the programs it was started from, number and
// every running program started from it (at any depth) are marked to end
// at their next call into the kernel (program::Program::is_ending)
QOS_CALL run::EndResult end(std::uint32_t caller, std::uint32_t number);

// EXIT from a thread that isn't the main one, on its core: the program it
// belongs to is asked to end, with exit_code. The thread itself ends after
// this (usermode::exit).
QOS_CALL void end_from_thread(std::uint32_t exit_code);

// The program that started the running program with this number (RUN);
// ::programs::NONE if none did or none runs with that number
QOS_CALL std::uint32_t parent_of(std::uint32_t number);

// Its program::Program::family; ::programs::NONE if none runs with that number
QOS_CALL std::uint32_t family_of(std::uint32_t number);

// DEBUG_PAGES: the address space of the running program with this number
// (0: the caller) on QKernel's output, as runs of pages (same flags, next
// to each other, in one part of the layout: QKernel, its image, heap,
// thread stacks, libraries, stack, the kernel area's parts, above 4GB),
// each with its frames; false if none runs with that number. On the boot
// processor (it activates the program's space for the walk).
QOS_CALL bool print_pages(std::uint32_t number);

// Create the topic programs::TOPIC and register the exports as the module
// "programs"; after events, before any module is loaded
QOS_CALL bool register_exports();

// Publish programs::ENDED for the program with this number, with its exit
// code in data[0] (program::end)
QOS_CALL void announce_end(std::uint32_t number, std::uint32_t exit_code);

} // namespace qos::programs
