# theanine

L-theanine (theanine) is a simple CLI tool for managing rtc wakealarm, hardware power scaling, cgroup freezing and sleep management.

# usage

To compile and install and maybe use (yes, I'm really lazy about writing makefiles):
```sh
git clone --depth 1 https://codeberg.org/kitb/theanine && cd theanine

curl -O https://raw.githubusercontent.com/cofyc/argparse/master/argparse.h
curl -O https://raw.githubusercontent.com/cofyc/argparse/master/argparse.c
curl -O https://raw.githubusercontent.com/rxi/log.c/master/src/log.h
curl -O https://raw.githubusercontent.com/rxi/log.c/master/src/log.c
curl -O https://raw.githubusercontent.com/antirez/sds/master/sds.h
curl -O https://raw.githubusercontent.com/antirez/sds/master/sds.c
curl -O https://raw.githubusercontent.com/nothings/stb/master/stb_ds.h
https://raw.githubusercontent.com/cxong/tinydir/master/tinydir.h
curl -O https://raw.githubusercontent.com/antirez/sds/master/sdsalloc.h

# A micro-header that I use in most of my projects.
cat << 'EOF' > time_util.h
#ifndef TIME_UTIL_H
#define TIME_UTIL_H

#include <stdint.h>

#if defined(_WIN32)
#include <windows.h>
static inline void sleep_ms(uint32_t ms) {
    Sleep(ms);
}
static inline uint64_t time_now_ms(void) {
    LARGE_INTEGER freq, counter;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&counter);
    return (uint64_t)((counter.QuadPart * 1000) / freq.QuadPart);
}
#else
#include <time.h>
#include <unistd.h>
static inline void sleep_ms(uint32_t ms) {
    usleep(ms * 1000);
}
static inline uint64_t time_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}
#endif

#endif
EOF

gcc -O2 -Wall -Wextra -Werror theanine.c sds.c log.c argparse.c -I. -lsystemd -o theanine
sudo cp theanine /usr/local/bin/

cd ..
rm -rf ./theanine

theanine -h
```
You can copy and paste this command into most terminals and press Enter. If it fails due to network issues, rerun the command. If the compiler or linker throws an error, send it to me in an issue. I'll try to respond as soon as possible, and it may take up to four days, be aware that this program is written entirely for Linux and the Linux ecosystem (the majority of desktops). Don't try to compile it on PowerShell/CMD with MinGW and MSVC, or I'll laugh at you, also, only compile it with gcc and clang. I use the GNU standards in my code.

I tried to make this as user-friendly as possible. You can find out how to use it by typing `theanine -h` in your terminal (no need to pilot or configure airplane or spaceship buttons, bruh):

```txt
Usage: theanine [options]
   or: theanine -p 'aria2c' -t 7200 --offline-cores -f 'firefox'
   or: theanine --wake-in 10800 --exec-user 'backup.sh' -t 1800 --offline-cores
theanine

    -h, --help            show this help message and exit
    -p, --process=<str>   target pid(s) or process name(s) to monitor
    -t, --time=<int>      watchdog deadline in seconds
    -f, --freeze=<str>    comma-separated process names to suspend in cgroup v2
    --offline-cores       offline secondary cpu cores (cores 2..N)
    --wake-in=<int>       schedule ACPI RTC wakealarm after N seconds
    --exec-user=<str>     execute command under caller UID (unprivileged POSIX context if exec-user-unsafe is false)
    --exec-user-unsafe    execute command with su
    --ulid                ignore the lid open event (if you have "critical tasks", or if this feature is "prone to false positives" on your device, be sure to enable it)
    --hibernate           use ACPI S4 (Hibernate) instead of S3 (Suspend)
    --suppress-display    force KMS backlight brightness to 0 on resume (Beta)
    -w, --what=<str>      systemd-logind inhibitor lock targets
    -v, --verbose         enable debug level logging
hardware power scaling, cgroup freezing, and RTC maintenance wake orchestrator.
```