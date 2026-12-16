// Copyright (C) 2026 karellopez
// SPDX-License-Identifier: GPL-3.0-only
// Part of naruto-rise-recomp (https://github.com/jorjbarbosa/naruto-rise-recomp); see LICENSE.

// ROAN_PORTABLE_GLIBC (CMakeLists.txt): the executable runs on systems with an older C library than the
// build's. glibc gives a function a new symbol version when its behaviour changes (or a function is added),
// and a program built against it asks for that version, which an older glibc lacks. The functions below,
// linked into the executable, take the place of the ones the build's headers and its static libstdc++ ask
// for in a version newer than 2.34, and call the older versions every glibc since 2.2.5 (or 2.7) has:
//   - the math functions with a new version in 2.35 to 2.43 (the same results: the new versions drop the old
//     error-handling wrappers);
//   - the C23 strtol and scanf family (2.38), which only add the 0b prefix and %b, unused here: the C99 ones;
//   - strlcpy, strlcat, wcslcpy, wcslcat (2.38) and arc4random (2.36), written here.
// No glibc header is included: it would redirect these names to the new versions. The definitions are hidden:
// exported, they would stand in for the C library's in every library the process loads (the graphics driver's
// among them), and the calls to the older versions, which the dynamic loader looks up in the executable first,
// would come back to them.
// packaging/appimage/make-appimage.sh checks the result (no version newer than 2.34 in the executable).

#ifdef ROAN_PORTABLE_GLIBC

#include <cstdarg>
#include <cstddef>

// name##_old: the function's oldest version, glibc's own.
#define ROAN_OLD_VERSION(name, version) __asm__(".symver " #name "_old, " #name "@" version);
// A definition of the executable's own, not exported.
#define ROAN_HIDDEN __attribute__((visibility("hidden")))

extern "C"
{
    float atan2f_old(float, float);
    float asinf_old(float);
    float acosf_old(float);
    float sqrtf_old(float);
    float log10f_old(float);
    double fmod_old(double, double);
    float fmodf_old(float, float);
    double hypot_old(double, double);
    ROAN_OLD_VERSION(atan2f, "GLIBC_2.2.5")
    ROAN_OLD_VERSION(asinf, "GLIBC_2.2.5")
    ROAN_OLD_VERSION(acosf, "GLIBC_2.2.5")
    ROAN_OLD_VERSION(sqrtf, "GLIBC_2.2.5")
    ROAN_OLD_VERSION(log10f, "GLIBC_2.2.5")
    ROAN_OLD_VERSION(fmod, "GLIBC_2.2.5")
    ROAN_OLD_VERSION(fmodf, "GLIBC_2.2.5")
    ROAN_OLD_VERSION(hypot, "GLIBC_2.2.5")

    ROAN_HIDDEN float atan2f(float y, float x) { return atan2f_old(y, x); }
    ROAN_HIDDEN float asinf(float x) { return asinf_old(x); }
    ROAN_HIDDEN float acosf(float x) { return acosf_old(x); }
    ROAN_HIDDEN float sqrtf(float x) { return sqrtf_old(x); }
    ROAN_HIDDEN float log10f(float x) { return log10f_old(x); }
    ROAN_HIDDEN double fmod(double x, double y) { return fmod_old(x, y); }
    ROAN_HIDDEN float fmodf(float x, float y) { return fmodf_old(x, y); }
    ROAN_HIDDEN double hypot(double x, double y) { return hypot_old(x, y); }

    // The C99 conversions, by their unversioned names (each has a single version).
    long c99_strtol(const char*, char**, int) __asm__("strtol");
    unsigned long c99_strtoul(const char*, char**, int) __asm__("strtoul");
    long long c99_strtoll(const char*, char**, int) __asm__("strtoll");
    unsigned long long c99_strtoull(const char*, char**, int) __asm__("strtoull");
    long c99_wcstol(const wchar_t*, wchar_t**, int) __asm__("wcstol");
    int c99_vsscanf(const char*, const char*, va_list) __asm__("__isoc99_vsscanf");
    int c99_vfscanf(void*, const char*, va_list) __asm__("__isoc99_vfscanf");

    ROAN_HIDDEN long __isoc23_strtol(const char* text, char** end, int base) { return c99_strtol(text, end, base); }
    ROAN_HIDDEN unsigned long __isoc23_strtoul(const char* text, char** end, int base) { return c99_strtoul(text, end, base); }
    ROAN_HIDDEN long long __isoc23_strtoll(const char* text, char** end, int base) { return c99_strtoll(text, end, base); }
    ROAN_HIDDEN unsigned long long __isoc23_strtoull(const char* text, char** end, int base) { return c99_strtoull(text, end, base); }
    ROAN_HIDDEN long __isoc23_wcstol(const wchar_t* text, wchar_t** end, int base) { return c99_wcstol(text, end, base); }

    ROAN_HIDDEN int __isoc23_vsscanf(const char* text, const char* format, va_list arguments)
    {
        return c99_vsscanf(text, format, arguments);
    }

    ROAN_HIDDEN int __isoc23_sscanf(const char* text, const char* format, ...)
    {
        va_list arguments;
        va_start(arguments, format);
        int result = c99_vsscanf(text, format, arguments);
        va_end(arguments);
        return result;
    }

    ROAN_HIDDEN int __isoc23_fscanf(void* stream, const char* format, ...)
    {
        va_list arguments;
        va_start(arguments, format);
        int result = c99_vfscanf(stream, format, arguments);
        va_end(arguments);
        return result;
    }

    // BSD's: copy what fits with a terminator; the length of source.
    ROAN_HIDDEN size_t strlcpy(char* destination, const char* source, size_t size)
    {
        size_t length = 0;
        while (source[length] != '\0')
            length++;
        if (size != 0)
        {
            size_t copied = length < size - 1 ? length : size - 1;
            for (size_t i = 0; i < copied; i++)
                destination[i] = source[i];
            destination[copied] = '\0';
        }
        return length;
    }

    ROAN_HIDDEN size_t strlcat(char* destination, const char* source, size_t size)
    {
        size_t used = 0;
        while (used < size && destination[used] != '\0')
            used++;
        if (used == size)
            return size + strlcpy(destination + size, source, 0);
        return used + strlcpy(destination + used, source, size - used);
    }

    ROAN_HIDDEN size_t wcslcpy(wchar_t* destination, const wchar_t* source, size_t size)
    {
        size_t length = 0;
        while (source[length] != L'\0')
            length++;
        if (size != 0)
        {
            size_t copied = length < size - 1 ? length : size - 1;
            for (size_t i = 0; i < copied; i++)
                destination[i] = source[i];
            destination[copied] = L'\0';
        }
        return length;
    }

    ROAN_HIDDEN size_t wcslcat(wchar_t* destination, const wchar_t* source, size_t size)
    {
        size_t used = 0;
        while (used < size && destination[used] != L'\0')
            used++;
        if (used == size)
            return size + wcslcpy(destination + size, source, 0);
        return used + wcslcpy(destination + used, source, size - used);
    }

    // std::random_device's source: the kernel's (getrandom, glibc 2.25).
    long system_getrandom(void*, size_t, unsigned int) __asm__("getrandom");

    ROAN_HIDDEN unsigned int arc4random(void)
    {
        unsigned int value = 0;
        unsigned char* bytes = reinterpret_cast<unsigned char*>(&value);
        size_t done = 0;
        for (int attempt = 0; done < sizeof(value) && attempt < 64; attempt++) // interrupted: again
        {
            long got = system_getrandom(bytes + done, sizeof(value) - done, 0);
            if (got > 0)
                done += size_t(got);
        }
        return value;
    }
}

#endif
