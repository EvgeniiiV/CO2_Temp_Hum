#pragma once

// Uses include/secrets.h when present, otherwise falls back to the example
// values so that a fresh checkout still builds. main.cpp reports at boot
// which one is in use.
#if __has_include("secrets.h")
#include "secrets.h"
#define SECRETS_FROM_EXAMPLE 0
#else
#include "secrets.example.h"
#define SECRETS_FROM_EXAMPLE 1
#endif
