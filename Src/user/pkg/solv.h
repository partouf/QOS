#pragma once

// libsolv's headers for C++: its Solvable has a member named "requires",
// a keyword since C++20, so the name is changed while they are read (the
// member's place and type stay what libsolv compiled: C++ code reaches it
// as solv_requires)
#define requires solv_requires
#include <solv/evr.h>
#include <solv/pool.h>
#include <solv/poolarch.h>
#include <solv/problems.h>
#include <solv/repo.h>
#include <solv/solver.h>
#include <solv/transaction.h>
#undef requires
