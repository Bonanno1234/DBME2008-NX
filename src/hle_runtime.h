#pragma once
#include "cpu.h"
#include <string>

void dbme_log(const char* fmt, ...);
bool hle_init(CPU& cpu, const std::string& base_dir);
void hle_shutdown();
void dispatch_call(CPU& cpu, uint32_t target);
void (*lookup_recomp_func(uint32_t va))(CPU&);
