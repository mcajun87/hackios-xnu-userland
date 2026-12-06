/*
 * inject_cellular.inc — CoreTelephony / SystemStatus live status integration
 * reading from /dev/annibale-modem
 * and kern.annibale.{modem_state,cellular_bars,cellular_operator,cellular_sim_state}.
 * Included by src/inject_app.c.
 */

#include <pthread.h>
#include <sys/sysctl.h>

struct annibale_modem_user_status {
	uint32_t magic;
	uint32_t state;
	uint32_t sim_state;
	uint32_t reg_state;
	uint32_t signal_bars;
	int32_t  rsrp_dbm;
	uint16_t mcc;
	uint16_t mnc;
	uint32_t ipv4_addr;
	uint32_t ipv4_gw;
	uint32_t ipv4_dns1;
	uint32_t ipv4_dns2;
	uint32_t mtu;
	uint32_t call_state;
	uint32_t sms_sent;
	uint32_t sms_received;
	char     rat[16];
	char     operator_name[32];
};

static bool
annibale_read_modem_snapshot(struct annibale_modem_user_status *status)
{
	int fd = open("/dev/annibale-modem", O_RDONLY | O_NONBLOCK);
	if (fd < 0) {
		return false;
	}
	ssize_t size = read(fd, status, sizeof(*status));
	close(fd);
	return size == (ssize_t)sizeof(*status) && status->magic == 0x414e4e4du;
}

/* Reuse each snapshot for two seconds while the monotonic clock is available. */
static pthread_mutex_t cell_cache_lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
	struct timespec last_poll;
	bool     polled;
	bool     service_snapshot_valid;
	bool     in_service;
	int      modem_state;
	int      bars; /* Negative when signal strength is unavailable. */
	int      sim_state;
	int      rsrp_dbm;
	uint16_t mcc;
	uint16_t mnc;
	char     rat[16];
	char     operator_name[32];
} cell_cache;

static void
annibale_refresh_cellular_state(void)
{
	struct timespec now;
	size_t sz;
	int val = 0;

	pthread_mutex_lock(&cell_cache_lock);
	bool clock_ok = clock_gettime(CLOCK_MONOTONIC, &now) == 0;
	if (clock_ok && cell_cache.polled &&
	    (now.tv_sec - cell_cache.last_poll.tv_sec < 2 ||
	    (now.tv_sec - cell_cache.last_poll.tv_sec == 2 && now.tv_nsec < cell_cache.last_poll.tv_nsec))) {
		pthread_mutex_unlock(&cell_cache_lock);
		return;
	}
	cell_cache = (__typeof__(cell_cache)){
		.last_poll = clock_ok ? now : (struct timespec){0},
		.polled = clock_ok,
		.bars = -1,
		.rsrp_dbm = -140,
	};

	sz = sizeof(val);
	if (sysctlbyname("kern.annibale.modem_state", &val, &sz, NULL, 0) == 0) {
		cell_cache.modem_state = val;
	}
	sz = sizeof(val);
	if (sysctlbyname("kern.annibale.cellular_bars", &val, &sz, NULL, 0) == 0) {
		cell_cache.bars = val < 0 ? 0 : (val > 4 ? 4 : val);
	}
	sz = sizeof(val);
	if (sysctlbyname("kern.annibale.cellular_sim_state", &val, &sz, NULL, 0) == 0) {
		cell_cache.sim_state = val;
	}
	sz = sizeof(val);
	if (sysctlbyname("kern.annibale.cellular_rsrp", &val, &sz, NULL, 0) == 0) {
		cell_cache.rsrp_dbm = val;
	}
	sz = sizeof(cell_cache.operator_name) - 1;
	if (sysctlbyname("kern.annibale.cellular_operator", cell_cache.operator_name, &sz, NULL, 0) == 0) {
		cell_cache.operator_name[sz] = '\0';
	} else {
		cell_cache.operator_name[0] = '\0';
	}

	/* Also read binary snapshot from /dev/annibale-modem when MCC/MNC or full status is available. */
	struct annibale_modem_user_status st;
	if (annibale_read_modem_snapshot(&st)) {
		/* OFF can come from a disabled driver or from standalone SSR. */
		cell_cache.service_snapshot_valid = st.state != 0;
		cell_cache.in_service = (st.state == 5 || st.state == 6) && st.sim_state == 2 && st.reg_state == 1;
		cell_cache.modem_state = (int)st.state;
		cell_cache.bars = (int)(st.signal_bars <= 4 ? st.signal_bars : 4);
		cell_cache.sim_state = (int)st.sim_state;
		cell_cache.rsrp_dbm = st.rsrp_dbm;
		cell_cache.mcc = st.mcc;
		cell_cache.mnc = st.mnc;
		strlcpy(cell_cache.rat, st.rat, sizeof(cell_cache.rat));
		strlcpy(cell_cache.operator_name, st.operator_name, sizeof(cell_cache.operator_name));
	}
	if (cell_cache.modem_state < 4) {
		cell_cache.bars = 0;
		cell_cache.mcc = 0;
		cell_cache.mnc = 0;
		cell_cache.operator_name[0] = '\0';
	}
	pthread_mutex_unlock(&cell_cache_lock);
}

/* CoreTelephony and SystemStatus read the modem status exported by the kernel. */
static IMP orig_ctcarrier_name;
static IMP orig_ctcarrier_mcc;
static IMP orig_ctcarrier_mnc;
static IMP orig_ctnetinfo_rat;
static IMP orig_ctnetinfo_svc_rat;
static IMP orig_st_signal_bars;
static IMP orig_st_service_state;

static id
nsstring_from_cstr(const char *s)
{
	Class strCls = objc_getClass("NSString");
	if (strCls == NULL || s == NULL) {
		return nil;
	}
	return ((id (*)(id, SEL, const char *))objc_msgSend)((id)strCls, sel_registerName("stringWithUTF8String:"), s);
}

static id
hooked_ctcarrier_name(id self, SEL cmd)
{
	char name[sizeof(cell_cache.operator_name)];
	annibale_refresh_cellular_state();
	pthread_mutex_lock(&cell_cache_lock);
	strlcpy(name, cell_cache.operator_name, sizeof(name));
	pthread_mutex_unlock(&cell_cache_lock);
	if (name[0] != '\0' && strcmp(name, "None") != 0) {
		return nsstring_from_cstr(name);
	}
	return orig_ctcarrier_name ? ((id (*)(id, SEL))orig_ctcarrier_name)(self, cmd) : nil;
}

static id
hooked_ctcarrier_mcc(id self, SEL cmd)
{
	uint16_t mcc;
	annibale_refresh_cellular_state();
	pthread_mutex_lock(&cell_cache_lock);
	mcc = cell_cache.mcc;
	pthread_mutex_unlock(&cell_cache_lock);
	if (mcc != 0) {
		char buf[16];
		snprintf(buf, sizeof(buf), "%03u", mcc);
		return nsstring_from_cstr(buf);
	}
	return orig_ctcarrier_mcc ? ((id (*)(id, SEL))orig_ctcarrier_mcc)(self, cmd) : nil;
}

static id
hooked_ctcarrier_mnc(id self, SEL cmd)
{
	uint16_t mnc;
	annibale_refresh_cellular_state();
	pthread_mutex_lock(&cell_cache_lock);
	mnc = cell_cache.mnc;
	pthread_mutex_unlock(&cell_cache_lock);
	if (mnc != 0) {
		char buf[16];
		snprintf(buf, sizeof(buf), "%02u", mnc);
		return nsstring_from_cstr(buf);
	}
	return orig_ctcarrier_mnc ? ((id (*)(id, SEL))orig_ctcarrier_mnc)(self, cmd) : nil;
}

static const char *
ct_rat_constant_for_kernel_rat(const char *rat)
{
	if (strcmp(rat, "5G") == 0 || strcmp(rat, "NR") == 0) {
		return "CTRadioAccessTechnologyNR";
	}
	if (strcmp(rat, "3G") == 0 || strcmp(rat, "UMTS") == 0) {
		return "CTRadioAccessTechnologyWCDMA";
	}
	if (strcmp(rat, "GSM") == 0) {
		return "CTRadioAccessTechnologyGSM";
	}
	if (strcmp(rat, "LTE") == 0) {
		return "CTRadioAccessTechnologyLTE";
	}
	return NULL;
}

static const char *
annibale_registered_ct_rat(void)
{
	annibale_refresh_cellular_state();
	pthread_mutex_lock(&cell_cache_lock);
	const char *ct_rat = cell_cache.in_service ? ct_rat_constant_for_kernel_rat(cell_cache.rat) : NULL;
	pthread_mutex_unlock(&cell_cache_lock);
	return ct_rat;
}

static id
hooked_ctnetinfo_rat(id self, SEL cmd)
{
	const char *ct_rat = annibale_registered_ct_rat();
	if (ct_rat != NULL) {
		return nsstring_from_cstr(ct_rat);
	}
	return orig_ctnetinfo_rat ? ((id (*)(id, SEL))orig_ctnetinfo_rat)(self, cmd) : nil;
}

static id
hooked_ctnetinfo_svc_rat(id self, SEL cmd)
{
	id orig = orig_ctnetinfo_svc_rat ? ((id (*)(id, SEL))orig_ctnetinfo_svc_rat)(self, cmd) : nil;
	if (orig != nil) {
		return orig;
	}
	const char *ct_rat = annibale_registered_ct_rat();
	if (ct_rat != NULL) {
		Class dictCls = objc_getClass("NSDictionary");
		id k = nsstring_from_cstr("0000000100000001");
		id v = nsstring_from_cstr(ct_rat);
		if (dictCls != NULL && k != nil && v != nil) {
			return ((id (*)(id, SEL, id, id))objc_msgSend)((id)dictCls,
			    sel_registerName("dictionaryWithObject:forKey:"), v, k);
		}
	}
	return nil;
}

static unsigned long
hooked_st_signal_bars(id self, SEL cmd)
{
	int state, bars;
	annibale_refresh_cellular_state();
	pthread_mutex_lock(&cell_cache_lock);
	state = cell_cache.modem_state;
	bars = cell_cache.bars;
	pthread_mutex_unlock(&cell_cache_lock);
	if (state >= 4 && bars >= 0) {
		return (unsigned long)bars;
	}
	return orig_st_signal_bars ? ((unsigned long (*)(id, SEL))orig_st_signal_bars)(self, cmd) : 0;
}

static unsigned long
hooked_st_service_state(id self, SEL cmd)
{
	annibale_refresh_cellular_state();
	pthread_mutex_lock(&cell_cache_lock);
	bool valid = cell_cache.service_snapshot_valid;
	bool in_service = cell_cache.in_service;
	pthread_mutex_unlock(&cell_cache_lock);
	if (valid) {
		return in_service ? 2 : 0; /* SystemStatus: Service / No Service. */
	}
	return orig_st_service_state ? ((unsigned long (*)(id, SEL))orig_st_service_state)(self, cmd) : 0;
}

enum {
	CELL_HOOK_CARRIER = 1u << 0,
	CELL_HOOK_NETINFO = 1u << 1,
	CELL_HOOK_SIMINFO = 1u << 2,
	CELL_HOOK_ALL     = CELL_HOOK_CARRIER | CELL_HOOK_NETINFO | CELL_HOOK_SIMINFO,
};
static unsigned cell_hooks_mask;

static void
watch_cellular_classes(void)
{
	if ((cell_hooks_mask & CELL_HOOK_ALL) == CELL_HOOK_ALL) {
		return;
	}
	if (!(cell_hooks_mask & CELL_HOOK_CARRIER) && objc_getClass("CTCarrier") != NULL) {
		watch("CTCarrier", "carrierName", (IMP)hooked_ctcarrier_name, &orig_ctcarrier_name);
		watch("CTCarrier", "mobileCountryCode", (IMP)hooked_ctcarrier_mcc, &orig_ctcarrier_mcc);
		watch("CTCarrier", "mobileNetworkCode", (IMP)hooked_ctcarrier_mnc, &orig_ctcarrier_mnc);
		cell_hooks_mask |= CELL_HOOK_CARRIER;
	}
	if (!(cell_hooks_mask & CELL_HOOK_NETINFO) && objc_getClass("CTTelephonyNetworkInfo") != NULL) {
		watch("CTTelephonyNetworkInfo", "currentRadioAccessTechnology", (IMP)hooked_ctnetinfo_rat, &orig_ctnetinfo_rat);
		watch("CTTelephonyNetworkInfo", "serviceCurrentRadioAccessTechnology", (IMP)hooked_ctnetinfo_svc_rat, &orig_ctnetinfo_svc_rat);
		cell_hooks_mask |= CELL_HOOK_NETINFO;
	}
	if (!(cell_hooks_mask & CELL_HOOK_SIMINFO) && objc_getClass("STTelephonyStatusDomainSIMInfo") != NULL) {
		watch("STTelephonyStatusDomainSIMInfo", "signalStrengthBars", (IMP)hooked_st_signal_bars, &orig_st_signal_bars);
		watch("STTelephonyStatusDomainSIMInfo", "serviceState", (IMP)hooked_st_service_state, &orig_st_service_state);
		cell_hooks_mask |= CELL_HOOK_SIMINFO;
	}
}

static void
app_dyld_image_added(const struct mach_header *mh, intptr_t vmaddr_slide)
{
	(void)mh;
	(void)vmaddr_slide;
	if ((cell_hooks_mask & CELL_HOOK_ALL) != CELL_HOOK_ALL) {
		watch_cellular_classes();
	}
	if (!app_vp9_hook_installed) {
		app_enable_webkit_vp9();
	}
}
