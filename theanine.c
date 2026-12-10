#if defined(ANDROID)
/*
	theanine-android section
*/

#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/reboot.h>
#include "sds.h"
#include "argparse.h"
#include "log.h"
#include <sys/stat.h>
#include <errno.h>
#include <signal.h>
#include <dirent.h>
#include <sys/resource.h>
#include <ctype.h>

#define APP_NAME "theanine-android"

#define SERVICE_DIR "/data/adb/service.d"
#define SCRIPT_NAME "theanine_rtc.sh"
#define SCRIPT_PATH SERVICE_DIR "/" SCRIPT_NAME

static inline void sdsClean(sds *s) {
    if (s && *s) {
        sdsfree(*s);
        *s = NULL;
    }
}
static inline void fpClosep(FILE **fp) {
    if (fp && *fp) {
        fclose(*fp);
        *fp = NULL;
    }
}

#define _cleanup_sds_ __attribute__((cleanup(sdsClean)))
#define _cleanup_fp_  __attribute__((cleanup(fpClosep)))

typedef struct {
    sds name;
    uid_t uid;
    bool isUidOnly;
} ImmortalTarget;

static volatile sig_atomic_t keepRunning = 1;

static void handleSigint(int sig) {
    (void)sig;
    keepRunning = 0;
}

static void runSystemCmd(const char *cmd) {
    if (!cmd || !*cmd) return;
    int status = system(cmd);
    (void)status;
}

__attribute__((warn_unused_result))
static sds readSysfsFile(const char *path) {
    _cleanup_fp_ FILE *f = fopen(path, "r");
    if (!f) return NULL;
    
    char buf[128];
    sds result = sdsempty();
    if (fgets(buf, sizeof(buf), f)) {
        result = sdscat(result, buf);
        sdstrim(result, "\r\n ");
    } else {
        sdsfree(result);
        result = NULL;
    }
    return result;
}

__attribute__((warn_unused_result))
static bool writeControlFile(const char *path, const char *val) {
    _cleanup_fp_ FILE *f = fopen(path, "w");
    if (!f) return false;
    
    size_t len = strlen(val);
    size_t written = fwrite(val, 1, len, f);
    return (written == len);
}

static ImmortalTarget *parseImmortalTargets(const char *targetsStr, int *outCount) {
    if (!targetsStr || !*targetsStr) {
        *outCount = 0;
        return NULL;
    }

    int count = 0;
    sds *tokens = sdssplitlen(targetsStr, (ssize_t)strlen(targetsStr), ",", 1, &count);
    if (!tokens || count == 0) {
        *outCount = 0;
        return NULL;
    }

    ImmortalTarget *targets = calloc((size_t)count, sizeof(ImmortalTarget));
    if (!targets) {
        sdsfreesplitres(tokens, count);
        *outCount = 0;
        return NULL;
    }

    for (int i = 0; i < count; i++) {
        sdstrim(tokens[i], " \t\r\n");
        char *endptr = NULL;
        unsigned long val = strtoul(tokens[i], &endptr, 10);
        if (*tokens[i] != '\0' && *endptr == '\0') {
            targets[i].uid = (uid_t)val;
            targets[i].isUidOnly = true;
            targets[i].name = sdsnew(tokens[i]);
        } else {
            targets[i].name = sdsnew(tokens[i]);
            targets[i].isUidOnly = false;
            targets[i].uid = 0;

            struct stat st;
            _cleanup_sds_ sds p1 = sdscatprintf(sdsempty(), "/data/data/%s", targets[i].name);
            if (stat(p1, &st) == 0) {
                targets[i].uid = st.st_uid;
            } else {
                _cleanup_sds_ sds p2 = sdscatprintf(sdsempty(), "/data/user/0/%s", targets[i].name);
                if (stat(p2, &st) == 0) {
                    targets[i].uid = st.st_uid;
                }
            }
        }
    }

    sdsfreesplitres(tokens, count);
    *outCount = count;
    return targets;
}

static void freeImmortalTargets(ImmortalTarget *targets, int count) {
    if (!targets) return;
    for (int i = 0; i < count; i++) {
        if (targets[i].name) {
            sdsfree(targets[i].name);
        }
    }
    free(targets);
}

static void applyImmortalFrameworkSettings(const ImmortalTarget *targets, int targetCount) {
    (void)!writeControlFile("/sys/power/wake_lock", "theanine_immortal\n");
    runSystemCmd("settings put global cached_apps_freezer disabled");
    runSystemCmd("device_config set_sync_disabled_for_tests persistent");
    runSystemCmd("device_config put activity_manager use_freezer false");
    runSystemCmd("device_config put activity_manager use_compaction false");
    runSystemCmd("device_config put activity_manager max_cached_processes 1024");
    runSystemCmd("device_config put activity_manager max_phantom_processes 2147483647");
    runSystemCmd("device_config put activity_manager max_empty_time_millis 3600000000");
    runSystemCmd("device_config put activity_manager power_check_max_cpu_1 100000");
    runSystemCmd("device_config put activity_manager power_check_max_cpu_2 100000");
    runSystemCmd("device_config put activity_manager power_check_max_cpu_3 100000");
    runSystemCmd("device_config put activity_manager power_check_max_cpu_4 100000");

    for (int i = 0; i < targetCount; i++) {
        if (!targets[i].isUidOnly && targets[i].name) {
            _cleanup_sds_ sds dCmd = sdscatprintf(sdsempty(), "dumpsys deviceidle whitelist +%s >/dev/null 2>&1", targets[i].name);
            runSystemCmd(dCmd);
            _cleanup_sds_ sds op1 = sdscatprintf(sdsempty(), "cmd appops set %s RUN_IN_BACKGROUND allow", targets[i].name);
            runSystemCmd(op1);
            _cleanup_sds_ sds op2 = sdscatprintf(sdsempty(), "cmd appops set %s RUN_ANY_IN_BACKGROUND allow", targets[i].name);
            runSystemCmd(op2);
            _cleanup_sds_ sds op3 = sdscatprintf(sdsempty(), "cmd appops set %s WAKE_LOCK allow", targets[i].name);
            runSystemCmd(op3);
            _cleanup_sds_ sds stb = sdscatprintf(sdsempty(), "cmd activity set-standby-bucket %s active", targets[i].name);
            runSystemCmd(stb);
        }
        if (targets[i].uid > 0) {
            _cleanup_sds_ sds np1 = sdscatprintf(sdsempty(), "cmd netpolicy add restrict-background-whitelist %u >/dev/null 2>&1", (unsigned int)targets[i].uid);
            runSystemCmd(np1);
            _cleanup_sds_ sds np2 = sdscatprintf(sdsempty(), "cmd netpolicy add app-idle-whitelist %u >/dev/null 2>&1", (unsigned int)targets[i].uid);
            runSystemCmd(np2);
        }
    }
}

static void applyPidProtection(pid_t pid, uid_t uid) {
    _cleanup_sds_ sds oomPath = sdscatprintf(sdsempty(), "/proc/%d/oom_score_adj", pid);
    (void)!writeControlFile(oomPath, "-1000");

    setpriority(PRIO_PROCESS, (id_t)pid, -20);

    _cleanup_sds_ sds pidStr = sdscatprintf(sdsempty(), "%d", pid);
    (void)!writeControlFile("/dev/cpuset/top-app/cgroup.procs", pidStr);

    if (uid > 0) {
        _cleanup_sds_ sds freezePath = sdscatprintf(sdsempty(), "/sys/fs/cgroup/uid_%u/pid_%d/cgroup.freeze", (unsigned int)uid, pid);
        (void)!writeControlFile(freezePath, "0");
    }
}

static void revertPidProtection(pid_t pid) {
    _cleanup_sds_ sds oomPath = sdscatprintf(sdsempty(), "/proc/%d/oom_score_adj", pid);
    (void)!writeControlFile(oomPath, "0");

    setpriority(PRIO_PROCESS, (id_t)pid, 0);

    _cleanup_sds_ sds pidStr = sdscatprintf(sdsempty(), "%d", pid);
    (void)!writeControlFile("/dev/cpuset/foreground/cgroup.procs", pidStr);
}

static bool isPidMatch(pid_t pid, const ImmortalTarget *target) {
    _cleanup_sds_ sds procDir = sdscatprintf(sdsempty(), "/proc/%d", pid);
    struct stat st;
    if (stat(procDir, &st) != 0) {
        return false;
    }

    if (target->isUidOnly) {
        return (st.st_uid == target->uid);
    }

    if (target->uid > 0 && st.st_uid == target->uid) {
        return true;
    }

    _cleanup_sds_ sds cmdlinePath = sdscatprintf(sdsempty(), "/proc/%d/cmdline", pid);
    _cleanup_fp_ FILE *f = fopen(cmdlinePath, "r");
    if (f) {
        char buf[256];
        if (fgets(buf, sizeof(buf), f)) {
            if (strstr(buf, target->name) != NULL) {
                return true;
            }
        }
    }
    return false;
}

static void revertImmortalSettings(const ImmortalTarget *targets, int targetCount) {
    (void)!writeControlFile("/sys/power/wake_unlock", "theanine_immortal\n");
    runSystemCmd("settings put global cached_apps_freezer enabled");
    runSystemCmd("device_config put activity_manager use_freezer true");
    runSystemCmd("device_config put activity_manager use_compaction true");
    runSystemCmd("device_config put activity_manager max_cached_processes 32");
    runSystemCmd("device_config put activity_manager max_phantom_processes 32");
    runSystemCmd("device_config put activity_manager max_empty_time_millis 1800000");

    for (int i = 0; i < targetCount; i++) {
        if (!targets[i].isUidOnly && targets[i].name) {
            _cleanup_sds_ sds dCmd = sdscatprintf(sdsempty(), "dumpsys deviceidle whitelist -%s >/dev/null 2>&1", targets[i].name);
            runSystemCmd(dCmd);
            _cleanup_sds_ sds op1 = sdscatprintf(sdsempty(), "cmd appops set %s RUN_IN_BACKGROUND default", targets[i].name);
            runSystemCmd(op1);
            _cleanup_sds_ sds op2 = sdscatprintf(sdsempty(), "cmd appops set %s RUN_ANY_IN_BACKGROUND default", targets[i].name);
            runSystemCmd(op2);
            _cleanup_sds_ sds op3 = sdscatprintf(sdsempty(), "cmd appops set %s WAKE_LOCK default", targets[i].name);
            runSystemCmd(op3);
            _cleanup_sds_ sds stb = sdscatprintf(sdsempty(), "cmd activity set-standby-bucket %s working_set", targets[i].name);
            runSystemCmd(stb);
        }
        if (targets[i].uid > 0) {
            _cleanup_sds_ sds np1 = sdscatprintf(sdsempty(), "cmd netpolicy remove restrict-background-whitelist %u >/dev/null 2>&1", (unsigned int)targets[i].uid);
            runSystemCmd(np1);
            _cleanup_sds_ sds np2 = sdscatprintf(sdsempty(), "cmd netpolicy remove app-idle-whitelist %u >/dev/null 2>&1", (unsigned int)targets[i].uid);
            runSystemCmd(np2);
        }
    }

    DIR *dir = opendir("/proc");
    if (dir) {
        struct dirent *entry;
        while ((entry = readdir(dir)) != NULL) {
            if (entry->d_name[0] < '0' || entry->d_name[0] > '9') continue;
            pid_t pid = (pid_t)atoi(entry->d_name);
            if (pid <= 1) continue;

            for (int i = 0; i < targetCount; i++) {
                if (isPidMatch(pid, &targets[i])) {
                    revertPidProtection(pid);
                    break;
                }
            }
        }
        closedir(dir);
    }
}

static int runImmortalMode(const char *targetsStr) {
    int targetCount = 0;
    ImmortalTarget *targets = parseImmortalTargets(targetsStr, &targetCount);
    if (!targets || targetCount == 0) {
        log_error("failed to parse immortal targets");
        return -1;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handleSigint;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);

    applyImmortalFrameworkSettings(targets, targetCount);
    (void)!writeControlFile("/proc/self/oom_score_adj", "-1000");

    log_info("monitoring target processes (press Ctrl+C to stop and revert) / for very strict OEMs, it is recommended to use this Xposed module for your important apps for a higher process survival reliability factor: https://codeberg.org/kitb/theanineAndroid/releases");

    while (keepRunning) {
        DIR *dir = opendir("/proc");
        if (dir) {
            struct dirent *entry;
            while ((entry = readdir(dir)) != NULL) {
                if (entry->d_name[0] < '0' || entry->d_name[0] > '9') continue;
                pid_t pid = (pid_t)atoi(entry->d_name);
                if (pid <= 1) continue;

                for (int i = 0; i < targetCount; i++) {
                    if (isPidMatch(pid, &targets[i])) {
                        applyPidProtection(pid, targets[i].uid);
                        break;
                    }
                }
            }
            closedir(dir);
        }

        for (int i = 0; i < 10 && keepRunning; i++) {
            usleep(100000);
        }
    }

    log_info("signal received; restoring previous system state...");
    revertImmortalSettings(targets, targetCount);
    freeImmortalTargets(targets, targetCount);
    log_info("system state restored successfully");

    return 0;
}

int deployOneshotScript(const char *cmd, int timeoutSec) {
    if (timeoutSec < 0) {
        log_error("invalid timeout value: %d", timeoutSec);
        return -1;
    }

    if (access(SCRIPT_PATH, F_OK) == 0) {
        log_error("target script already exists: %s", SCRIPT_PATH);
        return -1;
    }

    if (!cmd || strlen(cmd) == 0) {
        log_error("empty command provided"); // double check for sure
        return -1;
    }

    struct stat st;
    if (stat(SERVICE_DIR, &st) != 0 || !S_ISDIR(st.st_mode)) {
        if (mkdir(SERVICE_DIR, 0755) != 0 && errno != EEXIST) {
            log_error("failed to create %s: %s", SERVICE_DIR, strerror(errno));
            return -1;
        }
    }

    _cleanup_sds_ sds scriptContent = sdsempty();
    scriptContent = sdscat(scriptContent, "#!/system/bin/sh\n");
    scriptContent = sdscat(scriptContent, "rm -f \"$0\"\n\n");

    if (timeoutSec > 0) {
        scriptContent = sdscatprintf(scriptContent, "timeout=%d\n", timeoutSec);
        scriptContent = sdscat(scriptContent, "while [ \"$(getprop sys.boot_completed)\" != \"1\" ] && [ $timeout -gt 0 ]; do\n");
        scriptContent = sdscat(scriptContent, "    sleep 1\n");
        scriptContent = sdscat(scriptContent, "    timeout=$((timeout - 1))\n");
        scriptContent = sdscat(scriptContent, "done\n\n");
        scriptContent = sdscat(scriptContent, "[ \"$(getprop sys.boot_completed)\" = \"1\" ] || exit 1\n\n");
    } else {
        scriptContent = sdscat(scriptContent, "while [ \"$(getprop sys.boot_completed)\" != \"1\" ]; do\n");
        scriptContent = sdscat(scriptContent, "    sleep 1\n");
        scriptContent = sdscat(scriptContent, "done\n\n");
    }

    scriptContent = sdscat(scriptContent, cmd);
    scriptContent = sdscat(scriptContent, "\n");

    _cleanup_sds_ sds tempPath = sdscatprintf(sdsempty(), "%s/.tmp_%s", SERVICE_DIR, SCRIPT_NAME);

    if (!writeControlFile(tempPath, scriptContent)) {
        log_error("failed to write to %s", tempPath);
        unlink(tempPath);
        return -1;
    }

    if (chmod(tempPath, 0755) != 0) {
        log_warn("failed to set chmod 0755: %s", strerror(errno));
    }

    if (rename(tempPath, SCRIPT_PATH) != 0) {
        log_error("failed to rename to %s: %s", SCRIPT_PATH, strerror(errno));
        unlink(tempPath);
        return -1;
    }

    sync();

    return 0;
}

int cancelTask(void) {
    int status = 0;

    if (access("/sys/class/rtc/rtc0/wakealarm", F_OK) == 0) {
        if (!writeControlFile("/sys/class/rtc/rtc0/wakealarm", "0")) {
            log_error("failed to clear rtc wakealarm");
            status = -1;
        }
    }

    if (access(SCRIPT_PATH, F_OK) == 0) {
        if (unlink(SCRIPT_PATH) != 0) {
            log_error("failed to remove script: %s", SCRIPT_PATH);
            status = -1;
        }
    }

    _cleanup_sds_ sds tempPath = sdscatprintf(sdsempty(), "%s/.tmp_%s", SERVICE_DIR, SCRIPT_NAME);
    if (access(tempPath, F_OK) == 0) {
        unlink(tempPath);
    }

    sync();

    log_info("canceled successfully");
    return status;
}

__attribute__((warn_unused_result))
static bool isRtcWakeAlarmSet(void) {
    _cleanup_sds_ sds content = readSysfsFile("/sys/class/rtc/rtc0/wakealarm");
    if (!content || sdslen(content) == 0) {
        return false;
    }
    char *endptr = NULL;
    unsigned long long alarmEpoch = strtoull(content, &endptr, 10);
    if (endptr == content || alarmEpoch == 0) {
        return false;
    }
    return (alarmEpoch > (unsigned long long)time(NULL));
}

static bool armRtcWakeAlarm(uint64_t wakeEpoch) { /*
												  This feature has not yet been fully tested on Android / is currently under review;
												  however, some older SoCs do not support this feature.
												  */
    if (writeControlFile("/sys/class/rtc/rtc0/wakealarm", "0") != 0) {
    	log_error("failed to remove script: %s", SCRIPT_PATH);
    }
    _cleanup_sds_ sds epochStr = sdscatprintf(sdsempty(), "%llu\n", (unsigned long long)wakeEpoch);
    bool ok = writeControlFile("/sys/class/rtc/rtc0/wakealarm", epochStr);
    return ok;
}

int main(int argc, const char **argv) {
	/*
	In the Android version, the RTC wakealarm mechanism is completely different.
	In the Linux version, the alarm only wakes the device from S1 through S4,
	but waking it from S5 to S0 is a total headache.
	On laptops, computers, and Linux servers...
	for example, I personally set a BIOS password on my laptop, and it powers on but requires the password to boot.
	Also, the procedure for running a shell script at boot can vary between distributions and is not reliable.
	Now, back to the Android topic:
	  here, the device actually enters S5, reboots, and the script in /data/adb/service.d that you specified is executed (you must have Magisk or kernelsu),
	  and the script deletes itself before doing anything so it doesn't run again on subsequent restarts.
	  Also, this execution has high privileges, so you need to be careful about what you're running.
	*/
    int wakeInSec = 0;
    int timeoutSec = 0;
    int cancelTaskOpt = false;
    const char *execUserCmd = NULL;
    const char *immortalTargets = NULL;

    struct argparse_option options[] = {
        OPT_HELP(),
        OPT_STRING('i', "immortal", &immortalTargets, "comma-separated package names or UIDs to make immortal", NULL, 0, 0),
        OPT_INTEGER('t', "time", &timeoutSec, "script deadline in seconds", NULL, 0, 0),
        OPT_INTEGER(0, "wake-in", &wakeInSec, "schedule RTC wakealarm after N seconds", NULL, 0, 0),
        OPT_STRING(0, "exec-user", &execUserCmd, "execute one-shot command with service.d after the first boot", NULL, 0, 0),
        OPT_BOOLEAN('c', "cancel", &cancelTaskOpt, "cancel RTC wakealarm and service.d command", NULL, 0, 0),
        OPT_END(),
    };

    const char *usages[] = {
        "\x1b[32m\x1b[1m" APP_NAME "\x1b[0m --immortal <pack1,pack2,uid>",
        "\x1b[32m\x1b[1m" APP_NAME "\x1b[0m --wake-in <seconds>",
        "\x1b[32m\x1b[1m" APP_NAME "\x1b[0m <seconds>",
        NULL,
    };

    struct argparse argparse;
    argparse_init(&argparse, options, usages, 0);
    argparse_describe(&argparse, "\x1b[32m" APP_NAME "\x1b[0m", "scheduled RTC wake-up, execute command with service.d and system power-off");
    argc = argparse_parse(&argparse, argc, argv);

    if (cancelTaskOpt) {
    	return cancelTask();
    }

    if (immortalTargets != NULL) {
        if (geteuid() != 0) {
            log_error("root privileges required");
            return -1;
        }
        return runImmortalMode(immortalTargets);
    }
    
    if (wakeInSec <= 0 && argc > 0) {
        wakeInSec = atoi(argv[0]);
    }

    if (wakeInSec <= 0) {
        log_fatal("invalid or missing wake-in duration");
        return -1;
    }

    if (geteuid() != 0) {
        log_error("root privileges required");
        return -1;
    }
    
    if (isRtcWakeAlarmSet()) {
        log_fatal("a live RTC wake alarm was detected; aborting to avoid interference");
        return -1;
    }

    uint64_t wakeEpoch = (uint64_t)time(NULL) + (uint64_t)wakeInSec;
    log_info("scheduling RTC wakealarm: in %ds (target epoch: %llu)", wakeInSec, (unsigned long long)wakeEpoch);

    if (!armRtcWakeAlarm(wakeEpoch)) {
        log_fatal("failed to program /sys/class/rtc/rtc0/wakealarm");
        return -1;
    }

    if (execUserCmd != NULL) {
    	deployOneshotScript(execUserCmd, timeoutSec);
    }
    
    log_info("RTC wakealarm set successfully; powering off system");
    sync();
    reboot(RB_POWER_OFF);

    return 0;
}

#else
/*
	theanine-linux section
*/
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>
#include <pwd.h>
#include <grp.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <systemd/sd-bus.h>
#include <sys/prctl.h>
#include <math.h>
#include <cpuid.h>
#include <ryzenadj.h>
#include <cap-ng.h>
#include <sys/file.h>
#include <inttypes.h>

#define STB_DS_IMPLEMENTATION
#include "stb_ds.h"

#include "sds.h"
#include "tinydir.h"
#include "log.h"
#include "argparse.h"
#include "time_util.h"

#define MAX_CPUS 256
#define CGROUP_ICEBOX "/sys/fs/cgroup/theanine_icebox" // maybe the bast name?.
#define APP_NAME "theanine-linux"

#define TRIGGER_KERNEL_SLEEP_OR_FAIL(opt)                                      \
    do {                                                                       \
        int _opt = (opt);                                                      \
        if (!triggerKernelSleep(_opt)) {                                       \
            if (_opt == 1) {                                                   \
                log_fatal("failed to trigger kernel sleep state "              \
                          "(It's very likely that your swap space is not "     \
                          "sufficient, to enter this mode, make sure your "    \
                          "swap space is adequate by running swapon --show)"); \
            } else {                                                           \
                log_fatal("failed to trigger kernel sleep state");             \
            }                                                                  \
            return -1;                                                          \
        }                                                                      \
    } while (0)

typedef struct {
    pid_t pid;
    sds origCgroup;
} FrozenProcess;

typedef struct {
    pid_t pid;
    bool reportedExit;
} MonitoredTarget;

//typedef struct {
//    sds path;
//    sds origVal;
//} BacklightEntry;

static volatile sig_atomic_t isAppRunning = 1;
static int inhibitFd = -1;
static uint32_t ppdCookie = 0;
static uint8_t offlinedCpus[MAX_CPUS] = {0};

static FrozenProcess *frozenList = NULL;
static bool isFreezerActive = false;
static uid_t targetUid = 1000;

static sds *freezePatterns = NULL;
static MonitoredTarget *monitoredList = NULL;
// static BacklightEntry *savedBacklights = NULL;

static int optOfflineCores = false;
static int optHibernate = false;
static int unsafe = false;
// static bool optSuppressDisplay = false;
static int execUserCmdUnsafe = false;
static int ignoreLid = false;
static int allTasksAreDone = 0;

// for ryzen
uint32_t activeEcoWatts = 5;
static ryzen_access ryzenHandle = NULL;
static bool hardwareInspected = false;
static bool ryzenCapable = false;
static bool ecoThrottled = false;

static uint32_t baselineStapm = 25000;
static uint32_t baselineFast = 25000;
static uint32_t baselineSlow = 25000;
static const uint32_t minWatt = 4;
static const uint32_t maxWatt = 35;

static uint32_t ryzenAIntelEcoWatt = 0;

// for intel
static bool intelCapable = false;
static uint64_t baselinePl1Uw = 0;
static uint64_t baselinePl2Uw = 0;
static bool hasPl2Constraint = false;

static void handleSignal(int sig);
static bool writeControlFile(const char *path, const char *val);
static sds readSysfsFile(const char *path);

static void ryzenAIntelRestore(void) {
    if (!ecoThrottled) {
        return;
    }
    if (ryzenHandle) {
        set_stapm_limit(ryzenHandle, baselineStapm);
        set_fast_limit(ryzenHandle, baselineFast);
        set_slow_limit(ryzenHandle, baselineSlow);
        set_max_performance(ryzenHandle);
        ecoThrottled = false;
        log_info("restored CPU to default power profile (%.1fW)", baselineStapm / 1000.0f);
    } else if (intelCapable) {
        char buf[32];
        if (baselinePl1Uw > 0) {
            snprintf(buf, sizeof(buf), "%" PRIu64 "\n", baselinePl1Uw);
            writeControlFile("/sys/class/powercap/intel-rapl/intel-rapl:0/constraint_0_power_limit_uw", buf);
        }
        if (hasPl2Constraint && baselinePl2Uw > 0) {
            snprintf(buf, sizeof(buf), "%" PRIu64 "\n", baselinePl2Uw);
            writeControlFile("/sys/class/powercap/intel-rapl/intel-rapl:0/constraint_1_power_limit_uw", buf);
        }
        ecoThrottled = false;
        log_info("restored CPU to default power profile (%.1fW)", (double)baselinePl1Uw / 1000000.0);
    }
}

static int setRyzenAIntelEco(bool enable, uint32_t targetWatts) {
    if (!hardwareInspected) {
        hardwareInspected = true;
        unsigned int regA, regB, regC, regD;
        if (__get_cpuid(0, &regA, &regB, &regC, &regD)) {
            bool authenticAmd = (regB == 0x68747541 && regD == 0x69746e65 && regC == 0x444d4163);
            bool authenticIntel = (regB == 0x756e6547 && regD == 0x49656e69 && regC == 0x6c65746e);
            if (!authenticAmd && !authenticIntel) {
                log_warn("unsupported cpu detected, eco mode is disabled");
                ryzenCapable = false;
                intelCapable = false;
                return 0;
            }
            if (geteuid() != 0) {
                log_warn("root privileges required to manage CPU power limits, skipping");
                ryzenCapable = false;
                intelCapable = false;
                return 0;
            }
            if (authenticAmd) {
                ryzenHandle = init_ryzenadj();
                if (!ryzenHandle) {
                    log_warn("ryzen SMU is not accessible or unsupported, skipping");
                    ryzenCapable = false;
                    return 0;
                }
                if (init_table(ryzenHandle) == 0 && refresh_table(ryzenHandle) == 0) {
                    float stapmRead = get_stapm_limit(ryzenHandle);
                    float fastRead = get_fast_limit(ryzenHandle);
                    float slowRead = get_slow_limit(ryzenHandle);
                    if (!isnan(stapmRead) && stapmRead >= 10.0f && stapmRead < 500.0f) {
                        baselineStapm = (uint32_t)(stapmRead * 1000.0f + 0.5f);
                        baselineFast = (fastRead > 0.0f && fastRead < 500.0f) ? (uint32_t)(fastRead * 1000.0f + 0.5f) : baselineStapm;
                        baselineSlow = (slowRead > 0.0f && slowRead < 500.0f) ? (uint32_t)(slowRead * 1000.0f + 0.5f) : baselineStapm;
                        log_info("cached factory limits: %.1fW", stapmRead);
                    } else {
                        log_warn("current reading (%.1fW) is suspiciously low. Using default fallback: %.1fW", stapmRead, baselineStapm / 1000.0f);
                    }
                } else {
                    log_warn("could not read PM Table. Using default fallback: %.1fW", baselineStapm / 1000.0f);
                }
                ryzenCapable = true;
            } else if (authenticIntel) {
                const char *basePath = "/sys/class/powercap/intel-rapl/intel-rapl:0";
                const char *pl1Path = "/sys/class/powercap/intel-rapl/intel-rapl:0/constraint_0_power_limit_uw";
                const char *pl2Path = "/sys/class/powercap/intel-rapl/intel-rapl:0/constraint_1_power_limit_uw";

                if (access(basePath, F_OK) != 0) {
                    log_warn("intel-rapl sysfs interface missing, skipping");
                    intelCapable = false;
                    return 0;
                }

                sds rawPl1 = readSysfsFile(pl1Path);
                if (!rawPl1) {
                    log_warn("could not read baseline PL1 from sysfs");
                    intelCapable = false;
                    return 0;
                }

                baselinePl1Uw = strtoull(rawPl1, NULL, 10);
                sdsfree(rawPl1);

                if (baselinePl1Uw == 0) {
                    log_warn("invalid zero PL1 baseline read from sysfs");
                    intelCapable = false;
                    return 0;
                }
                if (access(pl2Path, F_OK) == 0) {
                    sds rawPl2 = readSysfsFile(pl2Path);
                    if (rawPl2) {
                        baselinePl2Uw = strtoull(rawPl2, NULL, 10);
                        sdsfree(rawPl2);
                        if (baselinePl2Uw > 0) {
                            hasPl2Constraint = true;
                        }
                    }
                }
                log_info("cached factory limits: %.1fW", (double)baselinePl1Uw / 1000000.0);
                intelCapable = true;
            }
        }
    }
    if (!intelCapable && (!ryzenCapable || !ryzenHandle)) {
        return 0;
    }
    if (!enable) {
        if (!ecoThrottled) {
            return 0;
        }
        ryzenAIntelRestore();
        return 0;
    }
    if (targetWatts > 0) {
        activeEcoWatts = targetWatts;
    }
    if (!unsafe) {
        if (activeEcoWatts < minWatt) {
            log_warn("target %dW is too low, clamping to safe %uW", activeEcoWatts, minWatt);
            activeEcoWatts = minWatt;
        } else if (activeEcoWatts > maxWatt) {
            log_warn("target %dW is too high, clamping to %uW", activeEcoWatts, maxWatt);
            activeEcoWatts = maxWatt;
        }
    }
    if (intelCapable) {
        uint64_t microWattsCap = (uint64_t)activeEcoWatts * 1000000ULL;
        char buf[32];
        int len = snprintf(buf, sizeof(buf), "%" PRIu64 "\n", microWattsCap);
        if (len > 0 && (size_t)len < sizeof(buf)) {
            writeControlFile("/sys/class/powercap/intel-rapl/intel-rapl:0/constraint_0_power_limit_uw", buf);
            if (hasPl2Constraint) {
                writeControlFile("/sys/class/powercap/intel-rapl/intel-rapl:0/constraint_1_power_limit_uw", buf);
            }
        }
    } else if (ryzenCapable && ryzenHandle) {
        uint32_t milliWattsCap = activeEcoWatts * 1000;
        set_stapm_limit(ryzenHandle, milliWattsCap);
        set_fast_limit(ryzenHandle, milliWattsCap);
        set_slow_limit(ryzenHandle, milliWattsCap);
        set_power_saving(ryzenHandle);
    }
    ecoThrottled = true;
    log_info("cpu throttled to eco mode: %dW", activeEcoWatts);
    return 0;
}

static void handleSignal(int sig) {
    (void)sig;
    isAppRunning = 0;
    if (ryzenAIntelEcoWatt > 0) {
        ryzenAIntelRestore();
    }
}

static inline void sdsClean(sds *targSds) {
    if (targSds && *targSds) {
        sdsfree(*targSds);
        *targSds = NULL;
    }
}
static inline void tinydirClosep(tinydir_dir *dir) {
    if (dir) tinydir_close(dir);
}
static inline void fdClosep(int *fd) {
    if (fd && *fd >= 0) {
        close(*fd);
        *fd = -1;
    }
}

#define _cleanup_tinydir_ __attribute__((cleanup(tinydirClosep)))
#define _cleanup_sds_     __attribute__((cleanup(sdsClean)))
#define _cleanup_fd_      __attribute__((cleanup(fdClosep)))
#define likely(x)         __builtin_expect(!!(x), 1) // !! --> bool only
#define unlikely(x)       __builtin_expect(!!(x), 0)

__attribute__((warn_unused_result))
static sds readSysfsFile(const char *path) {
    _cleanup_fd_ int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NULL;

    sds content = sdsempty();
    char chunk[256]; // definitely enough.
    ssize_t bytesRead;

    while ((bytesRead = read(fd, chunk, sizeof(chunk))) > 0) {
        content = sdscatlen(content, chunk, bytesRead);
    }
    return content;
}

static bool writeControlFile(const char *path, const char *val) {
    _cleanup_fd_ int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return false;
    ssize_t len = (ssize_t)strlen(val);
    ssize_t written = write(fd, val, len);
    return written == len;
}

__attribute__((warn_unused_result))
static uid_t resolveCallerUid(void) {
    const char *sudoUid = getenv("SUDO_UID");
    if (sudoUid) {
        uid_t u = (uid_t)atoi(sudoUid);
        if (u >= 1000) return u;
    }
    return getuid();
}

__attribute__((warn_unused_result))
static bool checkPidActive(pid_t pid) {
    int status;
    pid_t r = waitpid(pid, &status, WNOHANG);
    if (r > 0) return false;
    if (r == 0) return true;

    if (kill(pid, 0) == 0) {
        _cleanup_sds_ sds path = sdscatprintf(sdsempty(), "/proc/%d/stat", pid);
        _cleanup_sds_ sds statContent = readSysfsFile(path);
        if (statContent) {
            const char *paren = strrchr(statContent, ')');
            bool isZombie = (paren && paren[1] == ' ' && paren[2] == 'Z');
            return !isZombie;
        }
        return true;
    }
    return (errno == EPERM);
}

__attribute__((warn_unused_result))
static sds readProcessComm(pid_t pid) {
    _cleanup_sds_ sds path = sdscatprintf(sdsempty(), "/proc/%d/comm", pid);
    sds comm = readSysfsFile(path);

    if (comm) {
        sdstrim(comm, " \r\n\t");
        return comm;
    }
    return sdsnew("unknown");
}

__attribute__((warn_unused_result))
static sds readProcessCgroup(pid_t pid) {
    _cleanup_sds_ sds path = sdscatprintf(sdsempty(), "/proc/%d/cgroup", pid);
    _cleanup_sds_ sds raw = readSysfsFile(path);
    if (!raw) return NULL;

    int lineCount = 0;
    sds *lines = sdssplitlen(raw, sdslen(raw), "\n", 1, &lineCount);
    sds cgroupResult = NULL;

    for (int i = 0; i < lineCount; i++) {
        if (strncmp(lines[i], "0::", 3) == 0) {
            cgroupResult = sdsnew(lines[i] + 3);
            sdstrim(cgroupResult, " \r\n\t");
            break;
        }
    }

    sdsfreesplitres(lines, lineCount);
    return cgroupResult;
}

__attribute__((warn_unused_result))
static pid_t getParentPid(pid_t pid) {
    _cleanup_sds_ sds path = sdscatprintf(sdsempty(), "/proc/%d/status", pid);
    _cleanup_sds_ sds status = readSysfsFile(path);
    if (!status) return 0;

    int lineCount = 0;
    sds *lines = sdssplitlen(status, sdslen(status), "\n", 1, &lineCount);
    pid_t ppid = 0;

    for (int i = 0; i < lineCount; i++) {
        if (strncmp(lines[i], "PPid:", 5) == 0) {
            ppid = (pid_t)atoi(lines[i] + 5);
            break;
        }
    }

    sdsfreesplitres(lines, lineCount);
    return ppid;
}

__attribute__((warn_unused_result))
static bool isAncestorOfSelf(pid_t queryPid) {
    pid_t cur = getpid();
    while (cur > 1) {
        if (cur == queryPid) return true;
        pid_t ppid = getParentPid(cur);
        if (ppid <= 1 || ppid == cur) break;
        cur = ppid;
    }
    return (cur == queryPid);
}

__attribute__((warn_unused_result))
static bool isNumericString(const char *s) {
    if (!s || *s == '\0') return false;
    for (int i = 0; s[i]; i++) {
        if (s[i] < '0' || s[i] > '9') return false;
    }
    return true;
}

static void addMonitoredPid(pid_t p) {
    if (p <= 1) return;
    for (int i = 0; i < arrlen(monitoredList); i++) {
        if (monitoredList[i].pid == p) return;
    }
    MonitoredTarget target = {.pid = p, .reportedExit = false};
    arrpush(monitoredList, target);
}

static void resolveProcessNameToPid(const char *name) {
    _cleanup_tinydir_ tinydir_dir procDir;
    if (tinydir_open(&procDir, "/proc") < 0) return;

    size_t found = 0;
    _cleanup_sds_ sds searchPattern = sdsnew(name);

    while (procDir.has_next) {
        tinydir_file file;
        tinydir_readfile(&procDir, &file);

        if (likely((file.is_dir && isNumericString(file.name)))) { // It has a very negligible effect, but adding it doesn't cause any problems.
            pid_t pid = (pid_t)atoi(file.name);
            if (pid > 1 && pid != getpid() && !isAncestorOfSelf(pid)) {
                _cleanup_sds_ sds comm = readProcessComm(pid);

                _cleanup_sds_ sds cmdlinePath = sdscatprintf(sdsempty(), "/proc/%d/cmdline", pid);
                _cleanup_sds_ sds cmdline = readSysfsFile(cmdlinePath);

                bool matched = false;
                if (comm && strcasestr(comm, searchPattern)) {
                    matched = true;
                } else if (cmdline && sdslen(cmdline) > 0 && strcasestr(cmdline, searchPattern)) {
                    matched = true;
                }

                if (matched) {
                    addMonitoredPid(pid);
                    found++;
                }
            }
        }
        tinydir_next(&procDir);
    }

    if (found > 0) {
        log_info("resolved process target '%s': matched %zu pid(s)", searchPattern, found);
    } else {
        log_warn("no active processes found matching target '%s'", searchPattern);
    }
}

static void parseTargets(const char *input) {
    if (!input || strlen(input) == 0) return;

    _cleanup_sds_ sds raw = sdsnew(input);
    int count = 0;
    sds *tokens = sdssplitlen(raw, sdslen(raw), ",", 1, &count);

    for (int i = 0; i < count; i++) {
        sdstrim(tokens[i], " \t\r\n:");
        if (sdslen(tokens[i]) == 0) continue;

        if (isNumericString(tokens[i])) {
            addMonitoredPid((pid_t)atoi(tokens[i]));
        } else {
            resolveProcessNameToPid(tokens[i]);
        }
    }

    sdsfreesplitres(tokens, count);
}

__attribute__((warn_unused_result))
static size_t countActivePids(void) {
    size_t active = 0;
    for (int i = 0; i < arrlen(monitoredList); i++) {
        if (checkPidActive(monitoredList[i].pid)) {
            active++;
        } else if (!monitoredList[i].reportedExit) {
            monitoredList[i].reportedExit = true;
            _cleanup_sds_ sds commName = readProcessComm(monitoredList[i].pid);
            log_info("monitored target terminated: pid=%d, comm=%s", monitoredList[i].pid, commName);
        }
    }
    return active;
}

__attribute__((warn_unused_result))
static int acquireInhibitor(const char *what, const char *who, const char *why) { // what? who?? why!!!??
    sd_bus *bus = NULL;
    sd_bus_message *reply = NULL;
    sd_bus_error error = SD_BUS_ERROR_NULL;

    int r = sd_bus_open_system(&bus);
    if (r < 0) {
        log_error("sd_bus_open_system failed: code=%d", r);
        return r;
    }

    r = sd_bus_call_method(bus,
                           "org.freedesktop.login1",
                           "/org/freedesktop/login1",
                           "org.freedesktop.login1.Manager",
                           "Inhibit",
                           &error,
                           &reply,
                           "ssss", // I'm not a Java programmer, but I know what it feels like to declare arguments. (yes i am, I was just messing with you lol)
                           what, who, why, "block");
    if (r < 0) {
        log_error("inhibit request rejected: %s", error.message);
        sd_bus_error_free(&error);
        sd_bus_unref(bus);
        return r;
    }

    int tempFd = -1;
    sd_bus_message_read(reply, "h", &tempFd);
    int fd = dup(tempFd);

    sd_bus_message_unref(reply);
    sd_bus_unref(bus);
    return fd;
}

static void releaseInhibitor(void) {
    if (inhibitFd >= 0) {
        close(inhibitFd);
        log_info("inhibitor lock released: fd=%d", inhibitFd);
        inhibitFd = -1;
    }
}

__attribute__((warn_unused_result))
static bool isOtherProcessInhibited(const char *who) {
    if (!who) return false;

    sd_bus *bus = NULL;
    sd_bus_message *reply = NULL;
    sd_bus_error error = SD_BUS_ERROR_NULL;
    bool found = false;
    pid_t myPid = getpid();

    int r = sd_bus_open_system(&bus);
    if (r < 0) {
        log_error("sd_bus_open_system failed: %d", r);
        return false;
    }

    r = sd_bus_call_method(bus,
                           "org.freedesktop.login1",
                           "/org/freedesktop/login1",
                           "org.freedesktop.login1.Manager",
                           "ListInhibitors",
                           &error,
                           &reply,
                           NULL);
    if (r < 0) {
        log_error("ListInhibitors failed: %s", error.message);
        sd_bus_error_free(&error);
        sd_bus_unref(bus);
        return false;
    }

    if (sd_bus_message_enter_container(reply, SD_BUS_TYPE_ARRAY, "(ssssuu)") >= 0) {
        const char *what, *item_who, *why, *mode;
        uint32_t uid, pid;

        while (sd_bus_message_read(reply, "(ssssuu)", &what, &item_who, &why, &mode, &uid, &pid) > 0) {
            if (item_who && strcmp(item_who, who) == 0 && pid != (uint32_t)myPid) {
                found = true;
                break;
            }
        }
    }

    sd_bus_message_unref(reply);
    sd_bus_unref(bus);
    return found;
}

static void holdPowerProfile(void) {
    sd_bus *bus = NULL;
    sd_bus_message *reply = NULL;
    if (sd_bus_open_system(&bus) >= 0) {
        int r = sd_bus_call_method(bus,
                                   "net.hadess.PowerProfiles",
                                   "/net/hadess/PowerProfiles",
                                   "net.hadess.PowerProfiles",
                                   "HoldProfile",
                                   NULL,
                                   &reply,
                                   "sss",
                                   "power-saver",
                                   APP_NAME,
                                   APP_NAME);
        if (r >= 0) {
            sd_bus_message_read(reply, "u", &ppdCookie);
            sd_bus_message_unref(reply);
            log_info("power-profile held: profile=power-saver, cookie=%u", ppdCookie);
        }
        sd_bus_unref(bus);
    }
}

static void releasePowerProfile(void) {
    if (ppdCookie != 0) {
        sd_bus *bus = NULL;
        if (sd_bus_open_system(&bus) >= 0) {
            sd_bus_call_method(bus,
                               "net.hadess.PowerProfiles",
                               "/net/hadess/PowerProfiles",
                               "net.hadess.PowerProfiles",
                               "ReleaseProfile",
                               NULL, NULL,
                               "u",
                               ppdCookie);
            sd_bus_unref(bus);
            log_info("power-profile released: cookie=%u", ppdCookie);
        }
        ppdCookie = 0;
    }
}

static void offlineSecondaryCpus(void) {
    if (!optOfflineCores) return;

    int count = 0;
    for (int i = 2; i < MAX_CPUS; i++) {
        _cleanup_sds_ sds cpuPath = sdscatprintf(sdsempty(), "/sys/devices/system/cpu/cpu%d/online", i);
        if (access(cpuPath, W_OK) == 0) {
            _cleanup_sds_ sds val = readSysfsFile(cpuPath);
            if (val && sdslen(val) > 0 && val[0] == '1') {
                if (writeControlFile(cpuPath, "0")) {
                    offlinedCpus[i] = 1;
                    count++;
                }
            }
        }
    }
    if (ryzenAIntelEcoWatt > 0) {
        setRyzenAIntelEco(true, ryzenAIntelEcoWatt);
    }

    if (count > 0) {
        log_info("cpu hotplug: offlined %d secondary cores (cores 0 and 1 active)", count);
    }
}

static void restoreSecondaryCpus(void) {
    int count = 0;
    for (int i = 1; i < MAX_CPUS; i++) {
        if (!offlinedCpus[i]) continue;
        _cleanup_sds_ sds cpuPath = sdscatprintf(sdsempty(), "/sys/devices/system/cpu/cpu%d/online", i);
        if (writeControlFile(cpuPath, "1")) {
            count++;
        }
        offlinedCpus[i] = 0;
    }
    if (ryzenAIntelEcoWatt > 0) {
        setRyzenAIntelEco(false, 0);
    }

    if (count > 0) {
        log_info("cpu hotplug: restored %d secondary cores", count);
    }
}

static void parseFreezePatterns(const char *input) {
    if (!input || strlen(input) == 0) return;

    _cleanup_sds_ sds raw = sdsnew(input);
    int count = 0;
    sds *tokens = sdssplitlen(raw, sdslen(raw), ",", 1, &count);

    for (int i = 0; i < count; i++) {
        sdstrim(tokens[i], " \t\r\n:");
        if (sdslen(tokens[i]) > 0) {
            arrpush(freezePatterns, sdsdup(tokens[i]));
        }
    }

    sdsfreesplitres(tokens, count);
}

__attribute__((warn_unused_result))
static bool shouldFreezePid(pid_t pid) {
    if (pid <= 1 || isAncestorOfSelf(pid)) return false;

    _cleanup_sds_ sds statusPath = sdscatprintf(sdsempty(), "/proc/%d/status", pid);
    _cleanup_sds_ sds status = readSysfsFile(statusPath);
    if (!status) return false;

    uid_t uid = 0;
    int lineCount = 0;
    sds *lines = sdssplitlen(status, sdslen(status), "\n", 1, &lineCount);
    for (int i = 0; i < lineCount; i++) {
        if (sscanf(lines[i], "Uid:\t%d", &uid) == 1) break;
    }
    sdsfreesplitres(lines, lineCount);

    if (uid != targetUid) return false;

    _cleanup_sds_ sds comm = readProcessComm(pid);
    _cleanup_sds_ sds cmdPath = sdscatprintf(sdsempty(), "/proc/%d/cmdline", pid);
    _cleanup_sds_ sds cmdline = readSysfsFile(cmdPath);

    bool shouldFreeze = false;
    for (int i = 0; i < arrlen(freezePatterns); i++) {
        const char *tgt = freezePatterns[i];
        if ((comm && strcasestr(comm, tgt)) || (cmdline && sdslen(cmdline) > 0 && strcasestr(cmdline, tgt))) {
            shouldFreeze = true;
            break;
        }
    }
    return shouldFreeze;
}

static void engageTargetedFreezer(void) {
    if (arrlen(freezePatterns) == 0) return;
    if (access("/sys/fs/cgroup/cgroup.controllers", F_OK) != 0) return;
    if (mkdir(CGROUP_ICEBOX, 0755) < 0 && errno != EEXIST) return;

    _cleanup_tinydir_ tinydir_dir procDir;
    if (tinydir_open(&procDir, "/proc") < 0) return;

    size_t count = 0;
    _cleanup_sds_ sds matchedNames = sdsempty();

    while (procDir.has_next) {
        tinydir_file file;
        tinydir_readfile(&procDir, &file);

        if (file.is_dir && isNumericString(file.name)) {
            pid_t pid = (pid_t)atoi(file.name);
            if (pid > 1 && shouldFreezePid(pid)) {
                sds origCg = readProcessCgroup(pid);
                if (origCg) {
                    _cleanup_sds_ sds pidStr = sdscatprintf(sdsempty(), "%d\n", pid);
                    if (writeControlFile(CGROUP_ICEBOX "/cgroup.procs", pidStr)) {
                        FrozenProcess fp = {.pid = pid, .origCgroup = origCg};
                        arrpush(frozenList, fp);

                        if (count < 5) {
                            _cleanup_sds_ sds comm = readProcessComm(pid);
                            if (count > 0) matchedNames = sdscat(matchedNames, ", ");
                            matchedNames = sdscatsds(matchedNames, comm);
                        }
                        count++;
                    } else {
                        sdsfree(origCg);
                    }
                }
            }
        }
        tinydir_next(&procDir);
    }

    if (count > 0) {
        if (writeControlFile(CGROUP_ICEBOX "/cgroup.freeze", "1")) {
            isFreezerActive = true;
            log_info("freezer: suspended %zu target processes [%s%s]",
                     count, matchedNames, count > 5 ? ", ..." : "");
        }
    }
}

static void releaseTargetedFreezer(void) {
    if (!isFreezerActive && arrlen(frozenList) == 0) return;

    if (writeControlFile(CGROUP_ICEBOX "/cgroup.freeze", "0") != 0) {
        log_error("cannot write cgroup.freeze file");
        return;
    }

    size_t restored = 0;
    for (int i = 0; i < arrlen(frozenList); i++) {
        _cleanup_sds_ sds targetPath = sdsempty();
        if (frozenList[i].origCgroup && sdslen(frozenList[i].origCgroup) > 1) {
            targetPath = sdscatprintf(targetPath, "/sys/fs/cgroup%s/cgroup.procs", frozenList[i].origCgroup);
        } else {
            targetPath = sdscat(targetPath, "/sys/fs/cgroup/cgroup.procs");
        }

        _cleanup_sds_ sds pidStr = sdscatprintf(sdsempty(), "%d\n", frozenList[i].pid);
        if (writeControlFile(targetPath, pidStr)) {
            restored++;
        }

        sdsfree(frozenList[i].origCgroup);
    }

    arrfree(frozenList);
    frozenList = NULL;
    isFreezerActive = false;

    rmdir(CGROUP_ICEBOX);
    log_info("freezer: restored %zu processes to original cgroups", restored);
}

static void engageSystemState(void) {
    log_info("enforcing power state");
    holdPowerProfile();
    offlineSecondaryCpus();
    engageTargetedFreezer();
}

static void restoreSystemState(void) {
    log_info("restoring system state");
    releaseTargetedFreezer();
    releaseInhibitor();
    restoreSecondaryCpus();
    releasePowerProfile();
}

__attribute__((warn_unused_result))
static bool isRtcWakeAlarmSet(void) {
    _cleanup_sds_ sds content = readSysfsFile("/sys/class/rtc/rtc0/wakealarm");
    if (!content || sdslen(content) == 0) {
        return false;
    }
    char *endptr = NULL;
    unsigned long long alarmEpoch = strtoull(content, &endptr, 10);
    if (endptr == content || alarmEpoch == 0) {
        return false;
    }
    return (alarmEpoch > (unsigned long long)time(NULL));
}

__attribute__((warn_unused_result))
static bool armRtcWakeAlarm(uint64_t wakeEpoch) {
    writeControlFile("/sys/class/rtc/rtc0/wakealarm", "0");
    _cleanup_sds_ sds epochStr = sdscatprintf(sdsempty(), "%llu\n", (unsigned long long)wakeEpoch);
    bool ok = writeControlFile("/sys/class/rtc/rtc0/wakealarm", epochStr);
    return ok;
}

__attribute__((warn_unused_result))
static bool triggerKernelSleep(bool hibernate) {
    sync();
    const char *state = hibernate ? "disk" : "mem";
    log_info("entering kernel synchronous sleep state: /sys/power/state -> %s", state);
    return writeControlFile("/sys/power/state", state);
}

// static void suppressDisplayBacklight(void) { /* 
//                                              COM1: I will probably remove this function and its related code in the future. (maybe not).
//                                              my reason is that this method is kinda hack and might not work on all devices.
//                                              */
//     _cleanup_tinydir_ tinydir_dir dir;
//     if (tinydir_open(&dir, "/sys/class/backlight") < 0) return;

//     while (dir.has_next) {
//         tinydir_file file;
//         tinydir_readfile(&dir, &file);
//         if (file.is_dir && file.name[0] != '.') {
//             _cleanup_sds_ sds brightPath = sdscatprintf(sdsempty(), "/sys/class/backlight/%s/brightness", file.name);
//             sds currentVal = readSysfsFile(brightPath);
//             if (currentVal) {
//                 sdstrim(currentVal, " \r\n\t");
//                 BacklightEntry entry = {.path = sdsdup(brightPath), .origVal = currentVal};
//                 arrpush(savedBacklights, entry);
//                 writeControlFile(brightPath, "0");
//             }
//         }
//         tinydir_next(&dir);
//     }
//     log_info("KMS backlight brightness suppressed to zero");
// }

// static void restoreDisplayBacklight(void) { // Check COM1
//     for (int i = 0; i < arrlen(savedBacklights); i++) {
//         writeControlFile(savedBacklights[i].path, savedBacklights[i].origVal);
//         sdsfree(savedBacklights[i].path);
//         sdsfree(savedBacklights[i].origVal);
//     }
//     arrfree(savedBacklights);
//     savedBacklights = NULL;
//     log_info("KMS backlight brightness restored to original hardware values");
// }

__attribute__((warn_unused_result))
static bool isLidOpen(void) {
    if (ignoreLid) {
        return false;
    }
    _cleanup_tinydir_ tinydir_dir dir;
    if (tinydir_open(&dir, "/proc/acpi/button/lid") < 0) return false;

    bool openState = false;
    while (dir.has_next) {
        tinydir_file file;
        tinydir_readfile(&dir, &file);
        if (file.is_dir && file.name[0] != '.') {
            _cleanup_sds_ sds path = sdscatprintf(sdsempty(), "/proc/acpi/button/lid/%s/state", file.name); // It may produce a false positive.
            _cleanup_sds_ sds content = readSysfsFile(path);
            if (content) {
                if (strcasestr(content, "open") != NULL) {
                    openState = true;
                }
            }
        }
        tinydir_next(&dir);
    }
    return openState;
}

__attribute__((warn_unused_result))
static pid_t spawnAsUserAsync(const char *cmd, uid_t uid) { /* 
                                                            In my opinion, this is the safest method to prevent elevating to the parent process's access level(su or 0 or everything you call it). 
                                                            If you notice any issues(I mean Vulnerability) with this method, please let me know by opening an issue.
                                                            */
    log_info("this method can be unreliable! (spawnAsUserAsync); first test it with a shorter time interval to make sure it works.\n"
	         "If you run into any issues, report them on the repo's issue page.\n"
	         "As an alternative, you can run a daemon in the background using userdo (https://codeberg.org/kitb/userdo),\n"
	         "then use userdo with the exec-user-unsafe argument as a shortcut to execute with plain user privileges.");
    struct passwd *pwd = getpwuid(uid);
    if (!pwd) return -1;

    pid_t pid = fork();
    if (pid < 0) return -1;

    if (pid == 0) { // child
        clearenv();

        // start root section
        _cleanup_sds_ sds runtimeDir = sdscatprintf(sdsempty(), "/run/user/%u", pwd->pw_uid);
        _cleanup_sds_ sds waylandSock = sdscatprintf(sdsempty(), "%s/wayland-0", runtimeDir);
        setenv("XDG_RUNTIME_DIR", runtimeDir, 1);
        _cleanup_sds_ sds dbusPath = sdscatprintf(sdsempty(), "unix:path=%s/bus", runtimeDir);
        setenv("DBUS_SESSION_BUS_ADDRESS", dbusPath, 1);

        if (access(waylandSock, F_OK) == 0) {
            setenv("WAYLAND_DISPLAY", "wayland-0", 1); // I hate wayland
        } else {
            setenv("DISPLAY", ":0", 1);
        }
        // end root section

        capng_clear(CAPNG_SELECT_BOTH);
        if (capng_change_id(pwd->pw_uid, pwd->pw_gid, CAPNG_INIT_SUPP_GRP | CAPNG_CLEAR_BOUNDING) < 0) {
            _exit(126);
        }

        if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {
            _exit(126);
        }

        // start user section
        setenv("HOME", pwd->pw_dir, 1);
        setenv("USER", pwd->pw_name, 1);
        setenv("LOGNAME", pwd->pw_name, 1);
        setenv("PATH", "/usr/local/bin:/usr/bin:/bin", 1);
        if (pwd->pw_shell && pwd->pw_shell[0]) setenv("SHELL", pwd->pw_shell, 1);

        execl(pwd->pw_shell, pwd->pw_shell, "-l", "-c", cmd, (char *)NULL); /* 
                                                         It's probably possible to carry out shell injection attacks,
                                                         but answer this question, which idiot would carry out shell injection attacks on themselves?
                                                         Based on the threat model, this variable is captured directly from the user by the tool without any filtering, and this function is only meant to execute it.
                                                         If the user wants to do something wrong, they can do it in the shell environment rather than in the program.
                                                         */
        // end user section
        _exit(127);
    }
    return pid;
}

__attribute__((warn_unused_result))
static pid_t spawnAsUserAsyncUnsafe(const char *cmd) {  /*
                                                        As its name suggests, it's considered unsafe unless you want to do something that requires sudo/su.
                                                        execUserCmdUnsafe is false by default.
                                                        */
    pid_t pid = fork();
    if (pid < 0) return -1;

    if (pid == 0) {
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
    return pid;
}

int main(int argc, const char **argv) {
    signal(SIGINT, handleSignal);
    signal(SIGTERM, handleSignal);

    targetUid = resolveCallerUid();

    int timeoutSec = 0;
    int wakeInSec = 0;
    int verbose = 0;
    const char *targetsArg = NULL;
    const char *freezeArg = NULL;
    const char *execUserCmd = NULL;
    const char *whatLock = "idle:sleep:handle-lid-switch";
    const char *whoLock = APP_NAME;
    int lockFd = open("/run/lock/" APP_NAME ".lock", O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    int amITheFirstProc = (lockFd >= 0 && flock(lockFd, LOCK_EX | LOCK_NB) == 0);

    struct argparse_option options[] = {
        OPT_HELP(),
        OPT_STRING('p', "process", &targetsArg, "target pid(s) or process name(s) to monitor", NULL, 0, 0),
        OPT_INTEGER('t', "time", &timeoutSec, "watchdog deadline in seconds", NULL, 0, 0),
        OPT_INTEGER(0, "watt", &ryzenAIntelEcoWatt, "selected wattage for the processor \x1b[1m(enter 0 to prevent changes - 0 as default - \"\x1b[31monly Ryzen(amd)/Intel is supported\x1b[0m\x1b[1m\", on non-Ryzen/Intel devices this value will be ignored)\x1b[0m", NULL, 0, 0),
        OPT_STRING('f', "freeze", &freezeArg, "comma-separated process names to suspend in cgroup v2", NULL, 0, 0),
        OPT_BOOLEAN(0, "offline-cores", &optOfflineCores, "offline secondary cpu cores \x1b[1m(cores 2..N - enable this to use watt)\x1b[0m", NULL, 0, 0),
        OPT_INTEGER(0, "wake-in", &wakeInSec, "schedule ACPI RTC wakealarm after N seconds", NULL, 0, 0),
        OPT_STRING(0, "exec-user", &execUserCmd, "execute command under caller UID \x1b[1m(unprivileged POSIX context if exec-user-unsafe is false)\x1b[0m", NULL, 0, 0),
        OPT_BOOLEAN(0, "exec-user-unsafe", &execUserCmdUnsafe, "execute command with su", NULL, 0, 0),
        OPT_BOOLEAN(0, "ignore-lid", &ignoreLid, "ignore the lid open event \x1b[1m(if you have \"\x1b[31mcritical tasks\x1b[0m\x1b[1m\", or if this feature is \"\x1b[31mprone to false positives\x1b[0m\x1b[1m\" on your device, be sure to enable it)\x1b[0m", NULL, 0, 0),
        OPT_BOOLEAN(0, "hibernate", &optHibernate, "use ACPI S4 \x1b[1m(Hibernate)\x1b[0m instead of S3 \x1b[1m(Suspend)\x1b[0m", NULL, 0, 0),
        // OPT_BOOLEAN(0, "suppress-display", &optSuppressDisplay, "force KMS backlight brightness to 0 on resume \x1b[1m(Beta)\x1b[0m", NULL, 0, 0),
        OPT_BOOLEAN(0, "unsafe", &unsafe, "a series of safety limits, such as minimum and maximum wattage, are disabled \x1b[1m(\"\x1b[31mat your own risk\x1b[0m\x1b[1m\")\x1b[0m", NULL, 0, 0),
        OPT_STRING('w', "what", &whatLock, "systemd-logind inhibitor lock targets", NULL, 0, 0),
        OPT_BOOLEAN('v', "verbose", &verbose, "enable debug level logging", NULL, 0, 0),
        OPT_END(),
    };

    const char *usages[] = {
        "\x1b[32m\x1b[1m" APP_NAME "\x1b[0m [options]",
        "\x1b[32m\x1b[1m" APP_NAME "\x1b[0m -p 'aria2c' -t 7200 --offline-cores -f 'firefox'",
        "\x1b[32m\x1b[1m" APP_NAME "\x1b[0m --wake-in 10800 --exec-user 'backup.sh' -t 1800 --offline-cores",
        NULL,
    };

    struct argparse argparse;
    argparse_init(&argparse, options, usages, 0);
    argparse_describe(&argparse, "\x1b[32m" APP_NAME "\x1b[0m", "\x1b[33mhardware power scaling\x1b[0m, \x1b[36mcgroup freezing\x1b[0m, and \x1b[35mRTC maintenance wake orchestrator\x1b[0m.");
    argc = argparse_parse(&argparse, argc, argv);
    (void)argc;

    parseFreezePatterns(freezeArg);
    parseTargets(targetsArg);

    if (verbose) {
        log_set_level(LOG_DEBUG);
    } else {
        log_set_level(LOG_INFO);
    }

    if (ryzenAIntelEcoWatt > 0 && optOfflineCores == false) { // ignore eco mode when optOfflineCores is false
        ryzenAIntelEcoWatt = 0;
    }

    log_info("caller uid resolved: %u", targetUid);

    if (wakeInSec > 0 && !isRtcWakeAlarmSet()) {
        uint64_t wakeEpoch = (uint64_t)time(NULL) + wakeInSec;
        log_info("scheduling RTC wakealarm: in %ds (target epoch: %llu)", wakeInSec, (unsigned long long)wakeEpoch);

        if (!armRtcWakeAlarm(wakeEpoch)) {
            log_fatal("failed to program /sys/class/rtc/rtc0/wakealarm");
            return -1;
        }

        if (isOtherProcessInhibited(whoLock) == true) {
            log_info("waiting for the other process(es) locked by " APP_NAME " to finish their work ...");
            while (isOtherProcessInhibited(whoLock)) {
                if (unlikely((uint64_t)time(NULL) >= wakeEpoch)) {
                    goto BypassSleep;
                }
                sleep_ms(250);
            }
            TRIGGER_KERNEL_SLEEP_OR_FAIL(optHibernate);
        } else {
            TRIGGER_KERNEL_SLEEP_OR_FAIL(optHibernate);
        }

        BypassSleep:
        log_info("ACPI wake interrupt received; resuming userspace orchestrator");
    } else if (wakeInSec > 0 && isRtcWakeAlarmSet()) {
        log_fatal("a live RTC wake alarm was detected and the program stops to avoid interference (If the alarm was set by another " APP_NAME " process, make sure you specify the next alarm in the --exec-user section of the same alarm as the previous one. By placing the nearer alarms first in the shell script's execution, you can arrange them sequentially so they fire in order without any issues)");
        return -1;
    }

    _cleanup_sds_ sds inhibitReason = sdsnew(APP_NAME " maintenance session");
    if (timeoutSec > 0) {
        inhibitReason = sdscatprintf(inhibitReason, " [deadline=%ds]", timeoutSec);
    }

    log_info("acquiring inhibitor lock: what='%s', who='%s'", whatLock, whoLock);
    inhibitFd = acquireInhibitor(whatLock, whoLock, inhibitReason);

    if (inhibitFd < 0) {
        log_fatal("failed to acquire inhibitor lock: code=%d", inhibitFd);
        return -1;
    }

    if (amITheFirstProc) {
        engageSystemState();
    } else {
        log_warn("one or more additional active " APP_NAME " processes exist; to prevent interference; these processes defer the adjustment and restoration of system configuration settings to the initial process / freeze and offline-cores and ... is ignored for newer processes (Ignore this if you ran the program in user mode without sudo)");
    }

    // if (optSuppressDisplay) {
    //     suppressDisplayBacklight();
    // }

    if (execUserCmd != NULL) {
        pid_t spawnedPid;
        if (execUserCmdUnsafe) {
            spawnedPid = spawnAsUserAsyncUnsafe(execUserCmd);
        } else {
            spawnedPid = spawnAsUserAsync(execUserCmd, targetUid);
        }
        if (spawnedPid > 0) {
            if (execUserCmdUnsafe) {
                log_info("spawned privileged task: pid=%d, uid=%u, cmd='%s'", spawnedPid, targetUid, execUserCmd);
            } else {
                log_info("spawned unprivileged task: pid=%d, uid=%u, cmd='%s'", spawnedPid, targetUid, execUserCmd);
            }
            addMonitoredPid(spawnedPid);
        } else {
            if (execUserCmdUnsafe) {
                log_error("failed to spawn privileged task");
            } else {
                log_error("failed to spawn unprivileged task");
            }
        }
    }

    uint64_t startTime = time_now_ms();
    bool hasTargets = (arrlen(monitoredList) > 0);
    bool hasTimeout = (timeoutSec > 0);
    bool userIntervened = false;

    if (hasTargets && hasTimeout) {
        log_info("monitoring %zu target(s) with deadline: %ds", arrlen(monitoredList), timeoutSec);
    } else if (hasTargets) {
        log_info("monitoring %zu active target(s) indefinitely", arrlen(monitoredList));
    } else if (hasTimeout) {
        log_info("watchdog timer started: %ds", timeoutSec);
    } else {
        log_info("awaiting interrupt signal (SIGINT/SIGTERM)");
    }

    while (isAppRunning) {
        if (wakeInSec > 0 && isLidOpen()) {
            log_info("ACPI lid open event detected; terminating maintenance cycle");
            userIntervened = true;
            break;
        }

        if (hasTargets && countActivePids() == 0) {
            log_info("all monitored targets exited cleanly");
            break;
        }

        if (unlikely((hasTimeout && ((time_now_ms() - startTime) >= (uint64_t)timeoutSec * 1000)))) {
            if (hasTargets) {
                log_warn("deadline reached (%ds); aborting hold", timeoutSec);
            } else {
                log_info("watchdog timeout expired (%ds)", timeoutSec);
            }
            if (isOtherProcessInhibited(whoLock) == false) {
                allTasksAreDone++; // 1
            } else {
                log_info("sleep canceled: another process is actively inhibiting under '%s'", whoLock);
            }
            break;
        }

        sleep_ms(250);
    }

    // if (optSuppressDisplay) {
    //     restoreDisplayBacklight();
    // }

    if (isOtherProcessInhibited(whoLock) == false && amITheFirstProc) {
        restoreSystemState();
    } else if (isOtherProcessInhibited(whoLock) == true && amITheFirstProc) {
        log_info("waiting for the other process(es) locked by theanine to finish their work ...");
        while (isOtherProcessInhibited(whoLock)) {
            sleep_ms(250);
        }
        restoreSystemState();
        allTasksAreDone++; // 1 or 2
    } else {
        releaseInhibitor();
    }

    if ((wakeInSec > 0 && !userIntervened) || ((allTasksAreDone > 0) && (!isLidOpen()))) {
        log_info("maintenance cycle finished; returning to sleep");
        TRIGGER_KERNEL_SLEEP_OR_FAIL(optHibernate);
    }

    for (int i = 0; i < arrlen(freezePatterns); i++) {
        sdsfree(freezePatterns[i]);
    }
    arrfree(freezePatterns);
    arrfree(monitoredList);

    if (lockFd >= 0) {
        close(lockFd);
    }

    log_info("orchestrator shutdown complete");
    return 0;
}

#endif