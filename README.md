# theanine

L-theanine (theanine) is a simple CLI tool for managing rtc wakealarm, hardware power scaling, cgroup freezing and sleep management.

[![License: MPL 2.0](https://img.shields.io/badge/License-MPL_2.0-0060DF?style=flat&logo=mozilla&logoColor=white&labelColor=202124)](https://opensource.org/licenses/MPL-2.0)

## usage

To compile and install and maybe use (yes, I'm really lazy about writing makefiles):
```sh
sudo apt update
sudo apt install -y build-essential git cmake curl libpci-dev libsystemd-dev libcap-ng-dev

if [ ! -f /usr/local/include/ryzenadj.h ] || [ ! -f /usr/local/lib/libryzenadj.so ]; then
    rm -rf /tmp/RyzenAdj
    git clone --depth=1 https://github.com/FlyGoat/RyzenAdj.git /tmp/RyzenAdj
    cmake -B /tmp/RyzenAdj/build -S /tmp/RyzenAdj -DCMAKE_BUILD_TYPE=Release
    make -C /tmp/RyzenAdj/build -j$(nproc)
    sudo cp /tmp/RyzenAdj/lib/ryzenadj.h /usr/local/include/
    sudo cp /tmp/RyzenAdj/build/libryzenadj.so /usr/local/lib/
    sudo ldconfig
    rm -rf /tmp/RyzenAdj
fi

git clone --depth 1 https://codeberg.org/kitb/theanine && cd theanine
curl -O https://raw.githubusercontent.com/cofyc/argparse/master/argparse.h
curl -O https://raw.githubusercontent.com/cofyc/argparse/master/argparse.c
curl -O https://raw.githubusercontent.com/rxi/log.c/master/src/log.h
curl -O https://raw.githubusercontent.com/rxi/log.c/master/src/log.c
curl -O https://raw.githubusercontent.com/antirez/sds/master/sds.h
curl -O https://raw.githubusercontent.com/antirez/sds/master/sds.c
curl -O https://raw.githubusercontent.com/antirez/sds/master/sdsalloc.h
curl -O https://raw.githubusercontent.com/nothings/stb/master/stb_ds.h
curl -O https://raw.githubusercontent.com/cxong/tinydir/master/tinydir.h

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
    clock_gettime(CLOCK_BOOTTIME, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}
#endif

#endif
EOF

gcc -O2 -Wall -Wextra -Werror \
    theanine.c sds.c log.c argparse.c \
    -I. \
    -lsystemd -lryzenadj -lcap-ng -lm -Wl,-z,noexecstack \
    -o theanine

sudo cp theanine /usr/local/bin/

cd ..
rm -rf ./theanine

theanine -h
```
You can copy and paste this command into most terminals and press Enter. If it fails due to network issues, rerun the command. If the compiler or linker throws an error, send it to me in an issue. I'll try to respond as soon as possible, and it may take up to four days, be aware that this program is written entirely for Linux and the Linux ecosystem (the majority of desktops). Don't try to compile it on PowerShell/CMD with MinGW and MSVC, or I'll laugh at you, also, only compile it with gcc and clang. I use the GNU standards(extensions) in my code.
> The final binary, if you run ‘strip -s’ on it, is about 60 kilobytes. With the right flags and upx, it can be even smaller, down to about 30 kilobytes and less

I tried to make this as user-friendly as possible. You can find out how to use it by typing `theanine -h` in your terminal (no need to pilot or configure airplane or spaceship buttons, bruh):

```txt
Usage: theanine [options]
   or: theanine -p 'aria2c' -t 7200 --offline-cores -f 'firefox'
   or: theanine --wake-in 10800 --exec-user 'backup.sh' -t 1800 --offline-cores
theanine

    -h, --help            show this help message and exit
    -p, --process=<str>   target pid(s) or process name(s) to monitor
    -t, --time=<int>      watchdog deadline in seconds
    --watt=<int>          selected wattage for the processor (enter 0 to prevent changes - 0 as default - "only Ryzen(amd)/Intel is supported", on non-Ryzen/Intel devices this value will be ignored)
    -f, --freeze=<str>    comma-separated process names to suspend in cgroup v2
    --offline-cores       offline secondary cpu cores (cores 2..N - enable this to use watt)
    --wake-in=<int>       schedule ACPI RTC wakealarm after N seconds
    --exec-user=<str>     execute command under caller UID (unprivileged POSIX context if exec-user-unsafe is false)
    --exec-user-unsafe    execute command with su
    --ignore-lid          ignore the lid open event (if you have "critical tasks", or if this feature is "prone to false positives" on your device, be sure to enable it)
    --hibernate           use ACPI S4 (Hibernate) instead of S3 (Suspend)
    --unsafe              a series of safety limits, such as minimum and maximum wattage, are disabled ("at your own risk")
    -w, --what=<str>      systemd-logind inhibitor lock targets
    -v, --verbose         enable debug level logging
hardware power scaling, cgroup freezing, and RTC maintenance wake orchestrator.
```


## Why theanine
It's always been unclear to me why in my Linux distribution I can't have a doze mode or a lighter sleep state that lets me close my laptop lid or put my computer into a low-power state while my Steam download, movies, etc., run in the background. What's clear here is that we have states S0, S1, S2, S3, S4, and S5, and the closer you get to S5, the deeper your device's sleep becomes. (S1 and S2 are obsolete, of course) and eventually, in S5, it's considered off. But the problem starts here: the only state where the CPU is alive and doing work is S0, and from S1 onwards, the CPU is taken out of the circuit. If you want to stay in S0 or prevent it from going to sleep, after a day your laptop will reach the temperature of the sun's core. (The dilemma of 32-bit/AMD64 CPUs, while this problem doesn't exist in ARM and ARM64)

Now, one day I decided to build a S0.5 mode called theanine, named after the compound found in tea that provides alertness without raising heart rate (unlike caffeine). This state primarily affects the hardware through software tricks, such as disabling extra CPU cores and freezing power-hungry processes (like what Android's Doze feature does), among other minor tweaks. (I'll be working on it more in the future; for now, you can think of it as an experimental/fun project) and of course, you can also use the RTC wake alarm to scheduledly wake from S3 and S4 to perform a task (like a download) and then go back to sleep.

> To clarify further, S0.5 isn't a real state, it's just an example of how "theanine" works, and I made it to save my life from a sleepless and babysitting night for my download lists.

I would be very happy if we could bring this small project to fruition with your criticism, suggestions, and support, although I doubt there's anyone here besides myself.

## Runtime security and maintenance
It's true that I'm a very lazy person in many things, but security and threat-model understanding are one of my red lines. FD's are non-inheritable by default, and before a fork, cap-ng strips absolute root access from the child process unless the user specifies --exec-user-unsafe, and some other minor details.

but of course nothing is 100% secure and absolute security is an illusion. So if you have any suggestions, requests, or bug reports regarding this, please be sure to send them to me in the issues section.

## Warning
It's important to know that your device may encounter edge cases, even with fallback solutions in place. It's best to be cautious when using such tools. I have personally tested it on three laptops and one desktop running Debian, Mint, Ubuntu, and other distributions (X.Org is more stable in this regard than Wayland). However, this certainly does not guarantee complete stability, and due to the nature of hardware, testing cannot be replaced by simulators, as real hardware ecosystems involve complex interactions that cannot be fully simulated. For example, a laptop lid sensor might behave completely differently on another device.

## License
This project is licensed under the Mozilla Public License 2.0 (MPL-2.0).

> **AI Training & Data Mining Notice:**  
> Pursuant to Article 4(3) of EU Directive 2019/790, the author explicitly reserves all rights regarding Text and Data Mining, machine learning, and AI training for this repository and its contents.