// Copyright (C) 2026 Jorge Barbosa
// SPDX-License-Identifier: GPL-3.0-only
// Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

#include "log.h"

#include <cstdio>
#include <cstdlib>
#include <mutex>

bool g_trace = false;

static std::mutex g_logMutex;
static std::FILE* g_logFile = nullptr;

void LogToFile(std::FILE* file)
{
    std::lock_guard lock(g_logMutex);
    g_logFile = file;
}

void LogV(const char* format, va_list args)
{
    std::lock_guard lock(g_logMutex);
    if (g_logFile != nullptr)
    {
        va_list copy;
        va_copy(copy, args);
        vfprintf(g_logFile, format, copy);
        va_end(copy);
        fputc('\n', g_logFile);
        fflush(g_logFile);
    }
    vfprintf(stderr, format, args);
    fputc('\n', stderr);
    fflush(stderr);
}

void Log(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    LogV(format, args);
    va_end(args);
}

void Fatal(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    LogV(format, args);
    va_end(args);
    fflush(stderr);
    std::_Exit(1);
}
