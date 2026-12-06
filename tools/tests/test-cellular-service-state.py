#!/usr/bin/env python3
"""Exercise production cellular hooks with kernel snapshot fixtures."""
from pathlib import Path
import subprocess
import tempfile

source = (Path(__file__).resolve().parents[2] / "userland/src/inject/inject_cellular.inc").read_text()
abi = source[source.index("struct annibale_modem_user_status {"):source.index("/* CoreTelephony and SystemStatus read")]
originals = source[source.index("static IMP orig_ctcarrier_name;"):source.index("static id\nnsstring_from_cstr(")]
carrier_hooks = source[source.index("static id\nhooked_ctcarrier_name("):source.index("static const char *\nct_rat_constant_for_kernel_rat(")]
rat_hooks = source[source.index("static const char *\nct_rat_constant_for_kernel_rat("):source.index("static unsigned long\nhooked_st_signal_bars(")]
hooks = source[source.index("static unsigned long\nhooked_st_signal_bars("):source.index("static void\napp_dyld_image_added(")]
fixture = r'''
#include <assert.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
#define open fixture_open
#define read fixture_read
#define close fixture_close
#define time fixture_time
#define clock_gettime fixture_clock_gettime
#define pthread_mutex_t int
#define strlcpy fixture_strlcpy
#define nil ((id)0)
typedef void *id, *SEL, *Class;
typedef void (*IMP)(void);
static IMP carrier_voip;
static unsigned carrier_fields;
static int open(const char *, int, ...);
static ssize_t read(int, void *, size_t);
static int close(int);
static time_t now = 10;
static long nanos = 999000000;
static bool clock_fails;
static int locked;
static int sysctl_modem_state = -1, sysctl_bars = -1;
static const char *sysctl_operator, *sysctl_rat;
static bool sysctl_operator_copy_fails;
static time_t __attribute__((unused)) time(time_t *out) { (void)out; return now; }
static int __attribute__((unused)) clock_gettime(int id, struct timespec *out) {
    assert(id == CLOCK_MONOTONIC);
    if (clock_fails) return -1;
    out->tv_sec = now; out->tv_nsec = nanos; return 0;
}
static int sysctlbyname(const char *name, void *buf, size_t *size, void *in, size_t in_size) {
    assert(in == NULL && in_size == 0);
    int val = -1;
    if (strcmp(name, "kern.annibale.modem_state") == 0) val = sysctl_modem_state;
    if (strcmp(name, "kern.annibale.cellular_bars") == 0) val = sysctl_bars;
    if (val >= 0) {
        assert(*size == sizeof(val));
        memcpy(buf, &val, *size);
        return 0;
    }
    const char *value = NULL;
    if (strcmp(name, "kern.annibale.cellular_operator") == 0) value = sysctl_operator;
    if (strcmp(name, "kern.annibale.cellular_rat") == 0) value = sysctl_rat;
    if (value == NULL) return -1;
    size_t len = strlen(value) + 1;
    assert(len <= *size);
    memcpy(buf, value, len);
    *size = len;
    if (strcmp(name, "kern.annibale.cellular_operator") == 0 && sysctl_operator_copy_fails) return -1;
    return 0;
}
static size_t strlcpy(char *out, const char *s, size_t cap) {
    size_t n = strlen(s); size_t copy = n < cap - 1 ? n : cap - 1;
    memcpy(out, s, copy); out[copy] = 0; return n;
}
static id nsstring_from_cstr(const char *s) {
    static char text[2][32];
    static unsigned slot;
    slot ^= 1;
    strlcpy(text[slot], s, sizeof(text[slot]));
    return text[slot];
}
static Class objc_getClass(const char *name) {
    assert(strcmp(name, "NSDictionary") == 0 || strcmp(name, "CTCarrier") == 0 ||
        strcmp(name, "CTTelephonyNetworkInfo") == 0 || strcmp(name, "STTelephonyStatusDomainSIMInfo") == 0);
    return (Class)name;
}
static void watch(const char *name, const char *selector, IMP replacement, IMP *original) {
    if (strcmp(name, "CTCarrier") != 0) return;
    if (strcmp(selector, "allowsVOIP") == 0) {
        *original = carrier_voip;
        carrier_voip = replacement;
        return;
    }
    if (strcmp(selector, "carrierName") == 0) carrier_fields |= 1;
    if (strcmp(selector, "mobileCountryCode") == 0) carrier_fields |= 2;
    if (strcmp(selector, "mobileNetworkCode") == 0) carrier_fields |= 4;
}
static SEL sel_registerName(const char *name) { return (SEL)name; }
static id objc_msgSend(id self, SEL selector, id value, id key) {
    assert(strcmp(self, "NSDictionary") == 0);
    assert(strcmp(selector, "dictionaryWithObject:forKey:") == 0);
    assert(strcmp(key, "0000000100000001") == 0);
    return value;
}
#define PTHREAD_MUTEX_INITIALIZER 0
static void pthread_mutex_lock(int *lock) { assert(!*lock && !locked); *lock = locked = 1; }
static void pthread_mutex_unlock(int *lock) { assert(*lock && locked); *lock = locked = 0; }
'''
cases = r'''
static struct annibale_modem_user_status snapshot = { .magic = 0x414e4e4du, .state = 4, .sim_state = 1, .reg_state = 2 };
static int fd_value = 17, short_read;
static unsigned reads, closes, calls;
static int __attribute__((unused)) open(const char *path, int flags, ...) {
    assert(!strcmp(path, "/dev/annibale-modem") && flags == (O_RDONLY | O_NONBLOCK));
    return fd_value;
}
static ssize_t __attribute__((unused)) read(int fd, void *out, size_t size) {
    assert(fd == fd_value && size == sizeof(snapshot));
    reads++;
    memcpy(out, &snapshot, size);
    return size - short_read;
}
static int __attribute__((unused)) close(int fd) { assert(fd == fd_value); closes++; return 0; }
static unsigned long original(id self, SEL cmd) { (void)self; (void)cmd; calls++; return 7; }
static id original_carrier(id self, SEL cmd) { (void)self; (void)cmd; return "Native carrier"; }
static id original_rat(id self, SEL cmd) { (void)self; (void)cmd; return "Native RAT"; }
static bool voip_allowed;
static signed char original_voip(id self, SEL cmd) { (void)self; (void)cmd; return voip_allowed; }

static void check_native_voip(void) {
    carrier_voip = (IMP)original_voip;
    fd_value = 17;
    now += 2;
    /* Selected USIM needs PIN1, QMI is ready, and NAS is searching. */
    snapshot.state = 4; snapshot.sim_state = 1; snapshot.reg_state = 2;
    watch_cellular_classes();
    assert(carrier_fields == 7);
    assert(!((signed char (*)(id, SEL))carrier_voip)(0, 0));
    voip_allowed = true;
    assert(((signed char (*)(id, SEL))carrier_voip)(0, 0));
    assert(carrier_voip == (IMP)original_voip);
}

static void check_rat(const char *expected) {
    id rat = hooked_ctnetinfo_rat(0, 0);
    if (expected == NULL) assert(rat == nil);
    else assert(rat != nil && strcmp(rat, expected) == 0);
    id service = hooked_ctnetinfo_svc_rat(0, 0);
    if (expected == NULL) assert(service == nil);
    else assert(service != nil && strcmp(service, expected) == 0);
}

static void check_rat_registration(void) {
    fd_value = 17;
    snapshot.state = 4; snapshot.sim_state = 2; snapshot.reg_state = 2;
    strcpy(snapshot.rat, "5G");
    now += 2;
    check_rat(NULL);

    snapshot.state = 5; snapshot.reg_state = 1;
    strcpy(snapshot.rat, "Unknown");
    now += 2;
    check_rat(NULL);

    strcpy(snapshot.rat, "LTE");
    now += 2;
    check_rat("CTRadioAccessTechnologyLTE");
    snapshot.state = 6;
    strcpy(snapshot.rat, "5G");
    now += 2;
    check_rat("CTRadioAccessTechnologyNR");
    orig_ctnetinfo_svc_rat = (IMP)original_rat;
    assert(strcmp(hooked_ctnetinfo_svc_rat(0, 0), "Native RAT") == 0);
    orig_ctnetinfo_svc_rat = NULL;

    snapshot.reg_state = 3;
    now += 2;
    check_rat(NULL);
    snapshot.reg_state = 1; snapshot.sim_state = 1;
    now += 2;
    check_rat(NULL);

    snapshot.sim_state = 2;
    snapshot.rat[0] = '\0';
    now += 2;
    check_rat(NULL);

    orig_ctnetinfo_rat = orig_ctnetinfo_svc_rat = (IMP)original_rat;
    strcpy(snapshot.rat, "LTE");
    now += 2;
    assert(strcmp(hooked_ctnetinfo_rat(0, 0), "CTRadioAccessTechnologyLTE") == 0);

    short_read = 1;
    now += 2;
    check_rat("Native RAT");

    short_read = 0;
    snapshot.state = 0;
    now += 2;
    check_rat("Native RAT");
}

static void check_carrier_refresh(void) {
    orig_ctcarrier_name = (IMP)original_carrier;
    now += 2;
    snapshot.state = 5; snapshot.reg_state = 1;
    snapshot.mcc = 123; snapshot.mnc = 45;
    strcpy(snapshot.rat, "LTE");
    strcpy(snapshot.operator_name, "Previous carrier");
    assert(strcmp(hooked_ctcarrier_name(0, 0), "Previous carrier") == 0);

    snapshot.state = 4; snapshot.reg_state = 0;
    snapshot.mcc = 0; snapshot.mnc = 0;
    strcpy(snapshot.rat, "None");
    snapshot.operator_name[0] = '\0';
    assert(strcmp(hooked_ctcarrier_name(0, 0), "Previous carrier") == 0);
    now += 2;
    assert(strcmp(hooked_ctcarrier_name(0, 0), "Native carrier") == 0);

    sysctl_operator = "Previous carrier";
    sysctl_rat = "LTE";
    now += 2;
    assert(strcmp(hooked_ctcarrier_name(0, 0), "Native carrier") == 0);
    assert(strcmp(cell_cache.rat, "None") == 0);

    fd_value = -1;
    sysctl_modem_state = 5;
    sysctl_operator = "Sysctl carrier";
    orig_st_service_state = (IMP)original;
    now += 2;
    assert(strcmp(hooked_ctcarrier_name(0, 0), "Sysctl carrier") == 0);
    assert(cell_cache.modem_state == 5);
    check_rat(NULL);
    assert(hooked_st_service_state(0, 0) == 7);
}

static void check_display_refresh_failure(void) {
    orig_st_signal_bars = (IMP)original;
    fd_value = 17;
    snapshot.state = 5; snapshot.sim_state = 2; snapshot.reg_state = 1;
    snapshot.signal_bars = 4;
    strcpy(snapshot.operator_name, "Prior snapshot carrier");
    sysctl_modem_state = sysctl_bars = -1;
    sysctl_operator = NULL;

    now += 2;
    assert(hooked_st_signal_bars(0, 0) == 4);
    assert(strcmp(hooked_ctcarrier_name(0, 0), "Prior snapshot carrier") == 0);

    fd_value = -1;
    now++;
    assert(hooked_st_signal_bars(0, 0) == 4);
    assert(strcmp(hooked_ctcarrier_name(0, 0), "Prior snapshot carrier") == 0);
    now++;
    assert(hooked_st_signal_bars(0, 0) == 7 && "Expired bars must fall back to SystemStatus");
    assert(strcmp(hooked_ctcarrier_name(0, 0), "Native carrier") == 0);

    sysctl_modem_state = 5;
    sysctl_bars = 2;
    sysctl_operator = "Fresh sysctl carrier";
    now += 2;
    assert(hooked_st_signal_bars(0, 0) == 2);
    assert(strcmp(hooked_ctcarrier_name(0, 0), "Fresh sysctl carrier") == 0);

    sysctl_bars = -1;
    sysctl_operator = NULL;
    now += 2;
    assert(hooked_st_signal_bars(0, 0) == 7);
    assert(strcmp(hooked_ctcarrier_name(0, 0), "Native carrier") == 0);

    sysctl_bars = 0;
    sysctl_operator = "Incomplete sysctl carrier";
    sysctl_operator_copy_fails = true;
    now += 2;
    assert(hooked_st_signal_bars(0, 0) == 0);
    assert(strcmp(hooked_ctcarrier_name(0, 0), "Native carrier") == 0);
}

int main(void) {
    orig_st_service_state = (IMP)original;
    snapshot.state = 0; snapshot.sim_state = 0; snapshot.reg_state = 0;
    assert(hooked_st_service_state(0, 0) == 7); /* Disabled driver can expose valid OFF. */
    calls = reads = closes = 0;
    now += 2; snapshot.state = 4; snapshot.sim_state = 1; snapshot.reg_state = 2;
    assert(hooked_st_service_state(0, 0) == 0); /* QMI ready, DETECTED, searching. */
    now = 14; nanos = 0; snapshot.state = 5; snapshot.reg_state = 1;
    assert(hooked_st_service_state(0, 0) == 0 && reads == 1); /* Only 1.001 s elapsed. */
    nanos = 999000000;
    assert(hooked_st_service_state(0, 0) == 0 && reads == 2); /* Exactly 2 s; SIM still DETECTED. */
    snapshot.sim_state = 2;
    now += 2; snapshot.state = 4;
    assert(hooked_st_service_state(0, 0) == 0);
    now += 2; snapshot.state = 5;
    assert(hooked_st_service_state(0, 0) == 2);
    now += 2; snapshot.state = 6;
    assert(hooked_st_service_state(0, 0) == 2);
    unsigned cached_reads = reads;
    assert(hooked_st_service_state(0, 0) == 2 && reads == cached_reads);
    now += 2; snapshot.state = 99;
    assert(hooked_st_service_state(0, 0) == 0);
    now += 2; snapshot.state = 6;
    snapshot.reg_state = 3;
    assert(hooked_st_service_state(0, 0) == 0); /* Cached data state with current NAS denial. */
    now += 2; snapshot.state = 0; snapshot.sim_state = 0; snapshot.reg_state = 0;
    assert(hooked_st_service_state(0, 0) == 7); /* Same OFF after SSR; use the original callback. */
    now += 2; short_read = 1;
    assert(hooked_st_service_state(0, 0) == 7);
    now += 2; short_read = 0; snapshot.magic = 0;
    assert(hooked_st_service_state(0, 0) == 7);
    now += 2; fd_value = -1;
    assert(hooked_st_service_state(0, 0) == 7);
    assert(reads == 10 && closes == 10 && calls == 4);
    orig_st_service_state = 0;
    assert(hooked_st_service_state(0, 0) == 0);
    fd_value = 17; snapshot.magic = 0x414e4e4du;
    snapshot.state = 6; snapshot.sim_state = 2; snapshot.reg_state = 1;
    clock_fails = true;
    assert(hooked_st_service_state(0, 0) == 2 && reads == 11);
    snapshot.reg_state = 3;
    assert(hooked_st_service_state(0, 0) == 0 && reads == 12);
    clock_fails = false;
    assert(hooked_st_service_state(0, 0) == 0 && reads == 13);
    assert(hooked_st_service_state(0, 0) == 0 && reads == 13);
    check_carrier_refresh();
    check_rat_registration();
    check_display_refresh_failure();
    check_native_voip();
}
'''
with tempfile.TemporaryDirectory() as work:
    test = Path(work) / "cellular.c"
    exe = test.with_suffix("")
    test.write_text(fixture + abi + originals + carrier_hooks + rat_hooks + hooks + cases)
    subprocess.run(["clang", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", str(test), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("PASS: production cellular service-state, carrier and RAT hooks")
