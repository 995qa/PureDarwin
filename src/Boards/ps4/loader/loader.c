/* Copyright (c) 2026 The PureDarwin Project, SPDX-License-Identifier: MPL-2.0 OR BSD-2-Clause */
/*
 * PureDarwin PS4 loader: a freestanding GoldHEN PayLoader PIE ELF.
 * It reads the boot kernel collection and root disk image from /data,
 * builds the XNU boot information, and switches the CPU to XNU through
 * a ring0 kexec callback.
 */
#include <stdint.h>

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int64_t  i64;

#define NULL ((void *)0)
#define ALIGN_UP(x, a) (((x) + ((a) - 1)) & ~((u64)(a) - 1))

static void *memcpy(void *d, const void *s, u64 n)
{
	u8 *dp = (u8 *)d;
	const u8 *sp = (const u8 *)s;
	while (n--)
		*dp++ = *sp++;
	return d;
}

static void *memset(void *d, int c, u64 n)
{
	u8 *dp = (u8 *)d;
	while (n--)
		*dp++ = (u8)c;
	return d;
}

static int memcmp(const void *a, const void *b, u64 n)
{
	const u8 *x = (const u8 *)a, *y = (const u8 *)b;
	while (n--) {
		if (*x != *y)
			return (int)*x - (int)*y;
		x++;
		y++;
	}
	return 0;
}

static u64 strlen_(const char *s)
{
	u64 n = 0;
	while (s[n])
		n++;
	return n;
}

static int strcmp_(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return (u8)*a - (u8)*b;
}

extern char ps4_stub_page[] __attribute__((visibility("hidden")));
extern void ps4_jump_to_stub(u64 cr3, u64 stub_va) __attribute__((noreturn, visibility("hidden")));

/* ------------------------------------------------------------------ */
/* syscalls: libkernel_sys stubs when present, raw syscall fallback   */
/* ------------------------------------------------------------------ */

#define SYS_read   3
#define SYS_open   5
#define SYS_close  6
#define SYS_kexec  11
#define SYS_sync   36
#define SYS_fsync  95
#define SYS_mmap   477
#define SYS_lseek  478
#define SYS_klog   601

static inline i64 sys_call(u64 n, u64 a1, u64 a2, u64 a3, u64 a4, u64 a5, u64 a6)
{
	register u64 r10 __asm__("r10") = a4;
	register u64 r8 __asm__("r8") = a5;
	register u64 r9 __asm__("r9") = a6;
	u64 ret;
	u8 err;

	__asm__ volatile("syscall"
	                 : "=a"(ret), "=@ccc"(err), "+r"(r10), "+r"(r8), "+r"(r9)
	                 : "a"(n), "D"(a1), "S"(a2), "d"(a3)
	                 : "rcx", "r11", "memory");
	return err ? -(i64)ret : (i64)ret;
}

static u64 raw_open(const char *path, int flags, int mode)
{
	return (u64)sys_call(SYS_open, (u64)path, (u64)(i64)flags, (u64)(i64)mode, 0, 0, 0);
}

static u64 raw_read(int fd, void *buf, u64 len)
{
	return (u64)sys_call(SYS_read, (u64)(i64)fd, (u64)buf, len, 0, 0, 0);
}

static u64 raw_close(int fd)
{
	return (u64)sys_call(SYS_close, (u64)(i64)fd, 0, 0, 0, 0, 0);
}

static u64 raw_lseek(int fd, i64 off, int whence)
{
	return (u64)sys_call(SYS_lseek, (u64)(i64)fd, (u64)off, (u64)(i64)whence, 0, 0, 0);
}

static u64 raw_mmap(u64 addr, u64 len, int prot, int flags, i64 fd, u64 off)
{
	return (u64)sys_call(SYS_mmap, addr, len, (u64)(i64)prot, (u64)(i64)flags,
	                      (u64)fd, off);
}

static u64 raw_klog(int level, const char *s, int len)
{
	return (u64)sys_call(SYS_klog, (u64)(i64)level, (u64)s, (u64)(i64)len, 0, 0, 0);
}

static u64 raw_sync(void)
{
	return (u64)sys_call(SYS_sync, 0, 0, 0, 0, 0, 0);
}

static u64 raw_fsync(int fd)
{
	return (u64)sys_call(SYS_fsync, (u64)(i64)fd, 0, 0, 0, 0, 0);
}

static u64 (*sys_open_fn)(const char *, int, int);
static u64 (*sys_read_fn)(int, void *, u64);
static u64 (*sys_close_fn)(int);
static u64 (*sys_lseek_fn)(int, i64, int);
static u64 (*sys_mmap_fn)(u64, u64, int, int, i64, u64);
static u64 (*sys_klog_fn)(int, const char *, int);
static u64 (*sys_sync_fn)(void);
static u64 (*sys_fsync_fn)(int);

static u64 sys_kexec(u64 fn, u64 a1, u64 a2, u64 a3, u64 a4, u64 a5)
{
	return (u64)sys_call(SYS_kexec, fn, a1, a2, a3, a4, a5);
}

static void resolve_syscalls(u64 caller_ret)
{
	u64 page = caller_ret & ~0xfffULL;
	u32 found = 0;
	int p;

	sys_open_fn = raw_open;
	sys_read_fn = raw_read;
	sys_close_fn = raw_close;
	sys_lseek_fn = raw_lseek;
	sys_mmap_fn = raw_mmap;
	sys_klog_fn = raw_klog;
	sys_sync_fn = raw_sync;
	sys_fsync_fn = raw_fsync;
	if (caller_ret == 0)
		return;
	for (p = 0; p < 8 && (found & 0x7f) != 0x7f; p++) {
		const u8 *base = (const u8 *)(page - (u64)p * 0x1000);
		u64 off;
		for (off = 0; off + 12 <= 4096; off++) {
			const u8 *q = base + off;
			u32 num;
			if (q[0] != 0x48 || q[1] != 0xc7 || q[2] != 0xc0)
				continue;
			if (q[7] != 0x49 || q[8] != 0x89 || q[9] != 0xca ||
			    q[10] != 0x0f || q[11] != 0x05)
				continue;
			num = *(const u32 *)(q + 3);
			switch (num) {
			case SYS_open:
				sys_open_fn = (u64 (*)(const char *, int, int))(u64)q;
				found |= 1U << 0;
				break;
			case SYS_read:
				sys_read_fn = (u64 (*)(int, void *, u64))(u64)q;
				found |= 1U << 1;
				break;
			case SYS_close:
				sys_close_fn = (u64 (*)(int))(u64)q;
				found |= 1U << 2;
				break;
			case SYS_lseek:
				sys_lseek_fn = (u64 (*)(int, i64, int))(u64)q;
				found |= 1U << 3;
				break;
			case SYS_mmap:
				sys_mmap_fn = (u64 (*)(u64, u64, int, int, i64, u64))(u64)q;
				found |= 1U << 4;
				break;
			case SYS_klog:
				sys_klog_fn = (u64 (*)(int, const char *, int))(u64)q;
				break;
			case SYS_sync:
				sys_sync_fn = (u64 (*)(void))(u64)q;
				found |= 1U << 5;
				break;
			case SYS_fsync:
				sys_fsync_fn = (u64 (*)(int))(u64)q;
				found |= 1U << 6;
				break;
			default:
				break;
			}
		}
	}
}

#define LOADER_LOG_SIZE 8192
static char g_log[LOADER_LOG_SIZE];
static u32 g_log_len;
static volatile int g_in_ring0;
static int g_fb_shown;

static void log_append(const char *s)
{
	while (*s && g_log_len < LOADER_LOG_SIZE - 1)
		g_log[g_log_len++] = *s++;
	g_log[g_log_len] = 0;
}

static void klog_str(const char *s)
{
	log_append(s);
	(void)sys_klog_fn(7, s, 0);
}

static void klog_hex(const char *tag, u64 v)
{
	char buf[64];
	const char *p = tag;
	int i = 0;
	while (*p && i < 30)
		buf[i++] = *p++;
	buf[i++] = '0';
	buf[i++] = 'x';
	{
		int shift;
		for (shift = 60; shift >= 0; shift -= 4) {
			u32 n = (u32)((v >> shift) & 0xf);
			buf[i++] = (char)(n < 10 ? '0' + n : 'a' + n - 10);
		}
	}
	buf[i++] = '\n';
	buf[i] = 0;
	klog_str(buf);
}

static void klog_dec(const char *tag, u64 v)
{
	char buf[64];
	int i = 0;
	const char *p = tag;
	char tmp[24];
	int n = 0;
	while (*p && i < 30)
		buf[i++] = *p++;
	if (v == 0) {
		tmp[n++] = '0';
	} else {
		while (v && n < 24) {
			tmp[n++] = (char)('0' + (v % 10));
			v /= 10;
		}
	}
	while (n > 0)
		buf[i++] = tmp[--n];
	buf[i++] = '\n';
	buf[i] = 0;
	klog_str(buf);
}

static void show_fatal_screen(void);

static void spin_forever(void)
{
	show_fatal_screen();
	for (;;)
		__asm__ volatile("pause");
}

static void *xmmap(u64 len)
{
	u64 r;
	len = ALIGN_UP(len, 0x1000);
	r = sys_mmap_fn(0, len, 3, 0x1002, -1, 0);
	if ((i64)r < 0)
		return NULL;
	return (void *)r;
}

static int file_exists(const char *path)
{
	int fd;

	fd = (int)sys_open_fn(path, 0, 0);
	if (fd < 0)
		return 0;
	sys_close_fn(fd);
	return 1;
}

static int read_file_all(const char *path, void **out, u64 *out_size)
{
	int fd;
	i64 size;
	void *buf;
	u64 done = 0;

	*out = NULL;
	*out_size = 0;
	fd = (int)sys_open_fn(path, 0, 0);
	if (fd < 0) {
		klog_str("ps4-loader: open failed: ");
		klog_str(path);
		return -1;
	}
	size = (i64)sys_lseek_fn(fd, 0, 2);
	if (size <= 0) {
		klog_str("ps4-loader: size failed: ");
		klog_str(path);
		sys_close_fn(fd);
		return -1;
	}
	if ((u64)size > 0x100000000ULL) {
		klog_str("ps4-loader: file too large\n");
		sys_close_fn(fd);
		return -1;
	}
	sys_lseek_fn(fd, 0, 0);
	buf = xmmap((u64)size);
	if (!buf) {
		klog_str("ps4-loader: mmap failed\n");
		sys_close_fn(fd);
		return -1;
	}
	while (done < (u64)size) {
		u64 chunk = (u64)size - done;
		u64 got;
		if (chunk > 0x1000000ULL)
			chunk = 0x1000000ULL;
		got = sys_read_fn(fd, (u8 *)buf + done, chunk);
		if ((i64)got <= 0) {
			klog_str("ps4-loader: read failed\n");
			sys_close_fn(fd);
			return -1;
		}
		done += got;
	}
	/* flush GoldHEN's dirty file pages before kexec replaces Orbis */
	{
		i64 fr = (i64)sys_fsync_fn(fd);
		if (fr < 0) {
			klog_str("ps4-loader: fsync failed: ");
			klog_str(path);
			klog_str("\n");
		}
	}
	sys_close_fn(fd);
	*out = buf;
	*out_size = done;
	return 0;
}

/* ------------------------------------------------------------------ */
/* boot structures                                                    */
/* ------------------------------------------------------------------ */

typedef struct {
	u32 Type;
	u32 Pad;
	u64 PhysicalStart;
	u64 VirtualStart;
	u64 NumberOfPages;
	u64 Attribute;
} EfiMemoryRange;

typedef struct {
	u32 v_baseAddr;
	u32 v_display;
	u32 v_rowBytes;
	u32 v_width;
	u32 v_height;
	u32 v_depth;
} Boot_VideoV1;

typedef struct {
	u32 v_display;
	u32 v_rowBytes;
	u32 v_width;
	u32 v_height;
	u32 v_depth;
	u8  v_rotate;
	u8  v_resv_byte[3];
	u32 v_resv[6];
	u64 v_baseAddr;
} Boot_Video;

typedef struct {
	u16 Revision;
	u16 Version;
	u8  efiMode;
	u8  debugMode;
	u16 flags;
	char CommandLine[1024];
	u32 MemoryMap;
	u32 MemoryMapSize;
	u32 MemoryMapDescriptorSize;
	u32 MemoryMapDescriptorVersion;
	Boot_VideoV1 VideoV1;
	u32 deviceTreeP;
	u32 deviceTreeLength;
	u32 kaddr;
	u32 ksize;
	u32 efiRuntimeServicesPageStart;
	u32 efiRuntimeServicesPageCount;
	u64 efiRuntimeServicesVirtualPageStart;
	u32 efiSystemTable;
	u32 kslide;
	u32 performanceDataStart;
	u32 performanceDataSize;
	u32 keyStoreDataStart;
	u32 keyStoreDataSize;
	u64 bootMemStart;
	u64 bootMemSize;
	u64 PhysicalMemorySize;
	u64 FSBFrequency;
	u64 pciConfigSpaceBaseAddress;
	u32 pciConfigSpaceStartBusNumber;
	u32 pciConfigSpaceEndBusNumber;
	u32 csrActiveConfig;
	u32 csrCapabilities;
	u32 boot_SMC_plimit;
	u16 bootProgressMeterStart;
	u16 bootProgressMeterEnd;
	Boot_Video Video;
	u32 apfsDataStart;
	u32 apfsDataSize;
	u64 KC_hdrs_vaddr;
	u64 arvRootHashStart;
	u64 arvRootHashSize;
	u64 arvManifestStart;
	u64 arvManifestSize;
	u64 bsARVRootHashStart;
	u64 bsARVRootHashSize;
	u64 bsARVManifestStart;
	u64 bsARVManifestSize;
	u32 __reserved4[692];
} BootArgs;

_Static_assert(sizeof(BootArgs) == 4096, "boot_args size");

typedef struct {
	u64 Signature;
	u32 Revision;
	u32 HeaderSize;
	u32 CRC32;
	u32 Reserved;
} EfiTableHeader;

typedef struct {
	EfiTableHeader Hdr;
	u64 FirmwareVendor;
	u32 FirmwareRevision;
	u32 Pad;
	u64 ConsoleInHandle;
	u64 ConIn;
	u64 ConsoleOutHandle;
	u64 ConOut;
	u64 StandardErrorHandle;
	u64 StdErr;
	u64 RuntimeServices;
	u64 BootServices;
	u64 NumberOfTableEntries;
	u64 ConfigurationTable;
} EfiSystemTable64;

_Static_assert(sizeof(EfiSystemTable64) == 0x78, "EFI system table size");

/* ------------------------------------------------------------------ */
/* helper values                                                      */
/* ------------------------------------------------------------------ */

#define BI_PHYS_BASE      0x4000000ULL
#define BI_BOOTARGS_OFF   0x0000ULL
#define BI_EFI_OFF        0x1000ULL
#define BI_DT_OFF         0x2000ULL
#define BI_DT_MAX         0x8000ULL
#define BI_MMAP_OFF       0xA000ULL
#define BI_MMAP_MAX       0x10000ULL
#define BI_PFN_OFF        0x1A000ULL

#define HIGH_BASE         0x180000000ULL
#define HIGH_LIMIT        0x274000000ULL

#define STAGING_BASE      0xffff960000000000ULL

struct probe_info {
	u64 apic_id;
	u64 x2apic;
	u64 tsc_hz;
	u64 initial_tsc;
	u64 uart_base;
	u64 cr4;
	u64 cr3;
	u64 rec_ok;
	u64 fb_base;
	u64 fb_bytes;
	u64 apic_base;
	u64 mtrr_def;
	u64 mtrr_cap;
	u32 maxphy;
	u32 fb_width;
	u32 fb_height;
	u32 fb_pitch;
	u32 fb_crtc_offset;
	u32 fb_valid;
	u64 self_idx;
	u32 fb_raw_en;
	u32 fb_raw_ctl;
	u32 fb_raw_xe;
	u32 fb_raw_ye;
	u32 fb_raw_pitch;
	u32 fb_raw_plo;
	u32 fb_raw_phi;
	u32 fb_raw_ilo;
	u32 fb_raw_ihi;
	u32 crtc_ctl;
	u32 fb_cand_en[4];
	u64 fb_cand_geom[4];
	u64 fb_cand_addr[4];
};

struct final_req {
	u64 kernel_buf;
	u64 kernel_span;
	u64 bootinfo_buf;
	u64 bootinfo_size;
	u64 entry_phys;
	u64 root_buf;
	u64 root_size;
	u64 pfn_off;
	u64 high_reserved_end;
};

static struct probe_info g_probe;
static struct final_req g_final;
static u8 g_nvram_bank[0x2000] __attribute__((aligned(16)));

/* ------------------------------------------------------------------ */
/* CRC32, adler32, CHRP NVRAM                                         */
/* ------------------------------------------------------------------ */

static u32 crc32_std(u32 crc, const u8 *p, u64 n)
{
	u32 c = ~crc;
	u64 i;
	for (i = 0; i < n; i++) {
		int k;
		c ^= p[i];
		for (k = 0; k < 8; k++)
			c = (c >> 1) ^ (0xedb88320U & (0U - (c & 1U)));
	}
	return ~c;
}

static u32 adler32_buf(const u8 *buf, u64 len)
{
	u32 a = 1, b = 0;
	u64 i;
	for (i = 0; i < len; i++) {
		a = (a + buf[i]) % 65521U;
		b = (b + a) % 65521U;
	}
	return (b << 16) | a;
}

static u8 chrp_checksum(const u8 *hdr)
{
	u16 sum = hdr[0];
	u64 i;
	for (i = 2; i < 16; i++)
		sum += hdr[i];
	while (sum > 0xff)
		sum = (u16)((sum & 0xff) + (sum >> 8));
	return (u8)sum;
}

static void chrp_build_blank_bank(u8 *bank, u64 size)
{
	const char *hdr_name = "nvram";
	const char *com_name = "common";
	u64 i;

	memset(bank, 0, size);
	bank[0] = 0x5a;
	bank[2] = 2;
	bank[3] = 0;
	for (i = 0; hdr_name[i]; i++)
		bank[4 + i] = (u8)hdr_name[i];
	bank[1] = chrp_checksum(bank);
	bank[20] = 1;
	{
		u8 *com = bank + 32;
		u16 blocks = (u16)((size - 32) / 16);
		com[0] = 0x70;
		com[2] = (u8)(blocks & 0xff);
		com[3] = (u8)(blocks >> 8);
		for (i = 0; com_name[i]; i++)
			com[4 + i] = (u8)com_name[i];
		com[1] = chrp_checksum(com);
	}
	{
		u32 adler = adler32_buf(bank + 20, size - 20);
		bank[16] = (u8)(adler & 0xff);
		bank[17] = (u8)((adler >> 8) & 0xff);
		bank[18] = (u8)((adler >> 16) & 0xff);
		bank[19] = (u8)((adler >> 24) & 0xff);
	}
}

/* ------------------------------------------------------------------ */
/* device tree writer                                                 */
/* ------------------------------------------------------------------ */

struct dt {
	u8 *buf;
	u32 len;
	u32 cap;
	int overflow;
};

static void dt_put(struct dt *d, const void *p, u32 n)
{
	if (d->overflow || d->len + n > d->cap) {
		d->overflow = 1;
		return;
	}
	memcpy(d->buf + d->len, p, n);
	d->len += n;
}

static u32 dt_begin_node(struct dt *d)
{
	u32 off = d->len;
	u32 zero[2] = { 0, 0 };
	dt_put(d, zero, 8);
	return off;
}

static void dt_prop(struct dt *d, u32 node, const char *name, const void *val, u32 len)
{
	char nbuf[32];
	u32 plen = len;
	u32 pad = (len + 3U) & ~3U;
	u32 i;
	memset(nbuf, 0, sizeof(nbuf));
	for (i = 0; name[i] && i < 31; i++)
		nbuf[i] = name[i];
	dt_put(d, nbuf, 32);
	dt_put(d, &plen, 4);
	if (len)
		dt_put(d, val, len);
	if (pad > len) {
		u8 z = 0;
		while (len < pad) {
			dt_put(d, &z, 1);
			len++;
		}
	}
	if (!d->overflow) {
		u32 *cnt = (u32 *)(d->buf + node);
		cnt[0]++;
	}
}

static void dt_prop_str(struct dt *d, u32 node, const char *name, const char *s)
{
	dt_prop(d, node, name, s, (u32)strlen_(s) + 1);
}

static void dt_prop_u32(struct dt *d, u32 node, const char *name, u32 v)
{
	dt_prop(d, node, name, &v, 4);
}

static void dt_prop_u64(struct dt *d, u32 node, const char *name, u64 v)
{
	dt_prop(d, node, name, &v, 8);
}

static void dt_add_child(struct dt *d, u32 parent)
{
	if (!d->overflow)
		((u32 *)(d->buf + parent))[1]++;
}

static void dt_end_node_color(void) {}

/* ------------------------------------------------------------------ */
/* UUID helpers                                                       */
/* ------------------------------------------------------------------ */

static void fmt_uuid_upper(const u8 u[16], char out[37])
{
	static const char H[] = "0123456789ABCDEF";
	int i = 0, j;
	for (j = 0; j < 16; j++) {
		if (j == 4 || j == 6 || j == 8 || j == 10)
			out[i++] = '-';
		out[i++] = H[u[j] >> 4];
		out[i++] = H[u[j] & 15];
	}
	out[i] = 0;
}

static int hexval(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static int parse_uuid(const char *s, u8 out[16])
{
	int n = 0;
	while (*s) {
		if (*s == '-') {
			s++;
			continue;
		}
		if (n >= 16)
			return -1;
		int hi = hexval(s[0]);
		int lo = hexval(s[1]);
		if (hi < 0 || lo < 0)
			return -1;
		out[n++] = (u8)((hi << 4) | lo);
		s += 2;
	}
	return n == 16 ? 0 : -1;
}

/* ------------------------------------------------------------------ */
/* Mach-O parsing                                                     */
/* ------------------------------------------------------------------ */

struct mach_header_64 {
	u32 magic;
	u32 cputype;
	u32 cpusubtype;
	u32 filetype;
	u32 ncmds;
	u32 sizeofcmds;
	u32 flags;
	u32 reserved;
};

struct segment_command_64 {
	u32 cmd;
	u32 cmdsize;
	char segname[16];
	u64 vmaddr;
	u64 vmsize;
	u64 fileoff;
	u64 filesize;
	u32 maxprot;
	u32 initprot;
	u32 nsects;
	u32 flags;
};

#define LC_SEGMENT_64   0x19
#define LC_UNIXTHREAD   0x5
#define MH_DYLIB_IN_CACHE 0x80000000U

struct seg_ref {
	u64 vmaddr, vmsize, fileoff, filesize;
};

static int macho_prepare(const u8 *file, u64 fsize, u8 **image_out, u64 *span_out,
                         u64 *entry_off_out, u64 *kc_hdr_off_out)
{
	const struct mach_header_64 *mh;
	u64 p, end;
	u32 i;
	struct seg_ref segs[64];
	int nsegs = 0;
	u64 lowest = ~0ULL, highest = 0;
	u64 fileoff0_vm = 0;
	int have_fileoff0 = 0;
	u64 entry_vm = 0;
	int have_entry = 0;
	u8 *image;
	u64 span;

	if (fsize < sizeof(*mh))
		return -1;
	mh = (const struct mach_header_64 *)file;
	if (mh->magic != 0xfeedfacfU)
		return -1;
	p = sizeof(*mh);
	end = fsize;
	for (i = 0; i < mh->ncmds; i++) {
		u32 cmd, cmdsize;
		if (p + 8 > end)
			return -1;
		cmd = *(const u32 *)(file + p);
		cmdsize = *(const u32 *)(file + p + 4);
		if (cmdsize < 8 || p + cmdsize > end)
			return -1;
		if (cmd == LC_SEGMENT_64) {
			const struct segment_command_64 *sg;
			if (cmdsize < sizeof(*sg))
				return -1;
			sg = (const struct segment_command_64 *)(file + p);
			if (sg->vmsize == 0 || (sg->vmaddr == 0 && sg->filesize == 0)) {
				p += cmdsize;
				continue;
			}
			if (sg->filesize && (sg->fileoff > fsize || sg->fileoff + sg->filesize > fsize))
				return -1;
			if (nsegs >= 64)
				return -1;
			segs[nsegs].vmaddr = sg->vmaddr;
			segs[nsegs].vmsize = sg->vmsize;
			segs[nsegs].fileoff = sg->fileoff;
			segs[nsegs].filesize = sg->filesize;
			nsegs++;
			if (sg->vmaddr < lowest)
				lowest = sg->vmaddr;
			if (sg->vmaddr + sg->vmsize > highest)
				highest = sg->vmaddr + sg->vmsize;
			if (sg->fileoff == 0 && sg->filesize != 0) {
				fileoff0_vm = sg->vmaddr;
				have_fileoff0 = 1;
			}
		} else if (cmd == LC_UNIXTHREAD) {
			u64 q = p + 8, lcend = p + cmdsize;
			while (q + 8 <= lcend) {
				u32 flavor = *(const u32 *)(file + q);
				u32 count = *(const u32 *)(file + q + 4);
				u64 ssize = (u64)count * 4;
				u64 st = q + 8;
				if (st + ssize > lcend)
					break;
				if (flavor == 4 && ssize >= 168) {
					entry_vm = *(const u64 *)(file + st + 128);
					have_entry = 1;
				}
				q = st + ssize;
			}
		}
		p += cmdsize;
	}
	if (nsegs == 0 || lowest == ~0ULL || !have_entry)
		return -1;
	span = highest - lowest;
	if (span > 0x3F00000ULL)
		return -1;
	if (entry_vm < lowest || entry_vm >= highest)
		return -1;
	klog_str("ps4-loader: macho mmap\n");
	image = xmmap(ALIGN_UP(span, 0x1000));
	if (!image)
		return -1;
	memset(image, 0, ALIGN_UP(span, 0x1000));
	for (i = 0; i < (u32)nsegs; i++) {
		if (segs[i].filesize)
			memcpy(image + (segs[i].vmaddr - lowest), file + segs[i].fileoff,
			       segs[i].filesize);
	}
	klog_str("ps4-loader: macho copied\n");
	*image_out = image;
	*span_out = span;
	*entry_off_out = entry_vm - lowest;
	*kc_hdr_off_out = 0;
	if ((mh->flags & MH_DYLIB_IN_CACHE) && have_fileoff0 &&
	    fileoff0_vm >= lowest && fileoff0_vm < highest)
		*kc_hdr_off_out = fileoff0_vm - lowest;
	return 0;
}

/* ------------------------------------------------------------------ */
/* GPT + ext4 UUID                                                    */
/* ------------------------------------------------------------------ */

static const u8 linux_fs_guid_raw[16] = {
	0xaf, 0x3d, 0xc6, 0x0f, 0x83, 0x84, 0x72, 0x47,
	0x8e, 0x79, 0x3d, 0x69, 0xd8, 0x47, 0x7d, 0xe4
};

/* the image build fixes the GPT partition and ext4 filesystem UUID to this
 * value (rootUUID in nix/image-contents.nix); USB-root mode needs it without
 * reading the root image from /data */
#define PS4_ROOT_UUID "0F4A2E10-7C3B-4D5E-9A61-2B8C4D6E8F01"
#define PS4_USB_ROOT_MARKER "/data/puredarwin-ps4-usb-root"

struct root_info {
	u64 disk_size;
	u64 part_start;
	u64 part_size;
	char root_uuid[37];
	char ext4_uuid[37];
	u8 platform_uuid[16];
};

static int parse_root_image(const u8 *img, u64 img_size, struct root_info *ri)
{
	u64 entries_lba, count, esize, ent_off;
	u32 i;
	const u8 *entry = NULL;
	u64 part_start = 0;

	memset(ri, 0, sizeof(*ri));
	ri->disk_size = img_size;
	if (img_size < 512 || (img_size & 511))
		return -1;
	if (memcmp(img + 512, "EFI PART", 8) != 0)
		return -1;
	entries_lba = *(const u64 *)(img + 512 + 72);
	count = *(const u32 *)(img + 512 + 80);
	esize = *(const u32 *)(img + 512 + 84);
	if (esize < 128 || esize > 512 || count == 0 || count > 128)
		return -1;
	if (entries_lba > img_size / 512)
		return -1;
	ent_off = entries_lba * 512;
	for (i = 0; i < (u32)count; i++) {
		u64 off = ent_off + (u64)i * esize;
		if (off + 128 > img_size)
			return -1;
		if (memcmp(img + off, linux_fs_guid_raw, 16) == 0) {
			entry = img + off;
			break;
		}
	}
	if (!entry)
		return -1;
	part_start = *(const u64 *)(entry + 32) * 512;
	{
		u64 part_last = *(const u64 *)(entry + 40);
		if (part_last < *(const u64 *)(entry + 32))
			return -1;
		ri->part_start = part_start;
		ri->part_size = (part_last - *(const u64 *)(entry + 32) + 1) * 512;
	}
	if (entry[16] == 0 && entry[17] == 0 && entry[18] == 0 && entry[19] == 0)
		return -1;
	/* GPT GUID is mixed-endian; unswap to canonical bytes for UUID text. */
	{
		u8 g[16];
		memcpy(g, entry + 16, 16);
		u8 t;
		t = g[0]; g[0] = g[3]; g[3] = t;
		t = g[1]; g[1] = g[2]; g[2] = t;
		t = g[4]; g[4] = g[5]; g[5] = t;
		t = g[6]; g[6] = g[7]; g[7] = t;
		fmt_uuid_upper(g, ri->root_uuid);
	}
	if (part_start + 2048 <= img_size) {
		const u8 *sb = img + part_start + 1024;
		if (*(const u16 *)(sb + 0x38) == 0xef53) {
			fmt_uuid_upper(sb + 0x68, ri->ext4_uuid);
			if (parse_uuid(ri->root_uuid, ri->platform_uuid) != 0) {
				/* fall back to ext4 UUID bytes for platform uuid */
				memcpy(ri->platform_uuid, sb + 0x68, 16);
			}
		} else {
			klog_str("ps4-loader: no ext4 superblock\n");
			return -1;
		}
	} else {
		return -1;
	}
	if (ri->ext4_uuid[0] == 0)
		memcpy(ri->ext4_uuid, ri->root_uuid, 37);
	return 0;
}

/* ------------------------------------------------------------------ */
/* device tree construction                                           */
/* ------------------------------------------------------------------ */

static void build_devtree(u8 *buf, u32 cap, u32 *out_len, const char *cmdline,
                          const struct probe_info *pi, const struct root_info *ri,
                          u64 root_size, u64 pfn_count)
{
	struct dt d;
	u32 root, chosen, manifest, options, product, defaults, cpus, cpu, ps4root, pci, efi;
	u32 platform, kcompat;
	static const u16 vendor[] = { 'P','u','r','e','D','a','r','w','i','n',' ','P','S','4', 0 };
	u8 seed[256];
	u64 state;
	u32 i;
	char rm[256];
	u64 pfn_phys = BI_PHYS_BASE + BI_PFN_OFF;
	char uuid_bytes[16];

	memset(&d, 0, sizeof(d));
	d.buf = buf;
	d.cap = cap;
	memset(buf, 0, cap);
	chrp_build_blank_bank(g_nvram_bank, sizeof(g_nvram_bank));

	state = pi->initial_tsc ? pi->initial_tsc : 0xdeadbeefcafebabeULL;
	for (i = 0; i < sizeof(seed); i++) {
		state ^= state << 13;
		state ^= state >> 7;
		state ^= state << 17;
		seed[i] = (u8)state;
	}

	root = dt_begin_node(&d);
	dt_prop_str(&d, root, "name", "device-tree");
	dt_prop_str(&d, root, "compatible", "ps4");
	dt_prop_str(&d, root, "model", "PlayStation 4");

	chosen = dt_begin_node(&d);
	dt_prop_str(&d, chosen, "name", "chosen");
	dt_prop_str(&d, chosen, "boot-args", cmdline);
	dt_prop_str(&d, chosen, "crypto-hash-method", "sha2-384");
	{
		static const u8 chip[8] = { 0x50, 0x44, 0x56, 0x4d, 0, 0, 0, 1 };
		dt_prop(&d, chosen, "unique-chip-id", chip, sizeof(chip));
	}
	dt_prop_u32(&d, chosen, "chip-id", 0xfe00);
	dt_prop_u32(&d, chosen, "nvram-total-size", 0x2000);
	dt_prop_u32(&d, chosen, "nvram-bank-size", 0x2000);
	dt_prop_u32(&d, chosen, "nvram-bank-count", 1);
	dt_prop_u32(&d, chosen, "nvram-current-bank", 0);
	dt_prop(&d, chosen, "nvram-proxy-data", g_nvram_bank, sizeof(g_nvram_bank));
	dt_prop_u32(&d, chosen, "kernel-ctrr-to-be-enabled", 0);
	{
		char ustr[37];
		memcpy(ustr, ri->ext4_uuid, 37);
		dt_prop(&d, chosen, "boot-uuid", ustr, 37);
		dt_prop(&d, chosen, "apfs-preboot-uuid", ustr, 37);
	}
	{
		const char *a = "<dict><key>IOProviderClass</key><string>IOMedia</string>"
		                "<key>IOPropertyMatch</key><dict><key>UUID</key><string>";
		const char *b = "</string></dict></dict>";
		u32 k = 0;
		while (a[k] && k < sizeof(rm) - 64) {
			rm[k] = a[k];
			k++;
		}
		for (i = 0; i < 36 && k < sizeof(rm) - 32; i++)
			rm[k++] = ri->root_uuid[i];
		i = 0;
		while (b[i] && k < sizeof(rm) - 1)
			rm[k++] = b[i++];
		rm[k] = 0;
		dt_prop_str(&d, chosen, "root-matching", rm);
	}
	dt_prop_u32(&d, chosen, "boot-kernelcache-adler32", 0);
	dt_prop(&d, chosen, "random-seed", seed, sizeof(seed));
	dt_prop_str(&d, chosen, "booter-name", "boot.efi");
	dt_prop_str(&d, chosen, "booter-build-info", "boot.efi");
	dt_prop_u32(&d, chosen, "machine-signature", 0);
	dt_prop_u32(&d, chosen, "IOScreenLockState", 1);
	dt_prop_u32(&d, chosen, "IOFDEUserMatched", 0);
	manifest = dt_begin_node(&d);
	dt_prop_str(&d, manifest, "name", "manifest-properties");
	dt_prop_str(&d, manifest, "crypto-hash-method", "sha2-384");
	dt_add_child(&d, chosen);
	dt_add_child(&d, root);

	options = dt_begin_node(&d);
	dt_prop_str(&d, options, "name", "options");
	{
		u8 pu[16];
		if (parse_uuid(ri->root_uuid, pu) == 0)
			dt_prop(&d, options, "platform-uuid", pu, 16);
		else
			dt_prop(&d, options, "platform-uuid", ri->platform_uuid, 16);
	}
	dt_add_child(&d, root);

	product = dt_begin_node(&d);
	dt_prop_str(&d, product, "name", "product");
	dt_prop_str(&d, product, "product-name", "PureDarwin PS4");
	dt_add_child(&d, root);

	defaults = dt_begin_node(&d);
	dt_prop_str(&d, defaults, "name", "defaults");
	dt_prop_u32(&d, defaults, "vmm-present", 0);
	dt_add_child(&d, root);

	cpus = dt_begin_node(&d);
	dt_prop_str(&d, cpus, "name", "cpus");
	cpu = dt_begin_node(&d);
	dt_prop_str(&d, cpu, "name", "cpu@0");
	dt_prop_str(&d, cpu, "device_type", "cpu");
	dt_prop_str(&d, cpu, "state", "running");
	dt_prop_u32(&d, cpu, "reg", (u32)pi->apic_id);
	dt_add_child(&d, cpus);
	dt_add_child(&d, root);

	if (root_size != 0 && pfn_count != 0) {
		ps4root = dt_begin_node(&d);
		dt_prop_str(&d, ps4root, "name", "ps4-root");
		dt_prop_str(&d, ps4root, "compatible", "ps4-root");
		dt_prop_u64(&d, ps4root, "pfn-table", pfn_phys);
		dt_prop_u32(&d, ps4root, "pfn-count", (u32)pfn_count);
		dt_prop_u32(&d, ps4root, "block-size", 512);
		dt_prop_u64(&d, ps4root, "disk-size", root_size);
		dt_add_child(&d, root);
	}

	/*
	 * PCI host root for AppleI386PCI.  pci-bus-info is the legacy PCI BIOS
	 * block: maxBusNum, version, flags, then the config mechanism flags.
	 * Bus 0 with config mechanism 1 (ports 0xcf8/0xcfc) holds the GPU and
	 * the southbridge function 0x14.x, including the xHCI controller.
	 */
	pci = dt_begin_node(&d);
	dt_prop_str(&d, pci, "name", "pci");
	dt_prop_str(&d, pci, "compatible", "pci");
	{
		static const u8 pci_bus_info[8] = { 0x00, 0x02, 0x10, 0x00, 0x01, 0x00, 0x00, 0x00 };
		dt_prop(&d, pci, "pci-bus-info", pci_bus_info, sizeof(pci_bus_info));
	}
	dt_add_child(&d, root);

	if (pi->fb_valid) {
		u32 ps4fb = dt_begin_node(&d);
		dt_prop_str(&d, ps4fb, "name", "ps4-display");
		dt_prop_str(&d, ps4fb, "compatible", "puredarwin,ps4-framebuffer");
		dt_prop_str(&d, ps4fb, "device_type", "display");
		dt_prop_u64(&d, ps4fb, "framebuffer-base", pi->fb_base);
		dt_prop_u64(&d, ps4fb, "framebuffer-size", pi->fb_bytes);
		dt_prop_u32(&d, ps4fb, "width", pi->fb_width);
		dt_prop_u32(&d, ps4fb, "height", pi->fb_height);
		dt_prop_u32(&d, ps4fb, "rowbytes", pi->fb_pitch * 4);
		dt_prop_u32(&d, ps4fb, "depth", 32);
		dt_add_child(&d, root);
	}

	efi = dt_begin_node(&d);
	dt_prop_str(&d, efi, "name", "efi");
	dt_prop(&d, efi, "firmware-vendor", vendor, sizeof(vendor));
	dt_prop_u32(&d, efi, "firmware-revision", 1);
	dt_prop_str(&d, efi, "firmware-abi", "EFI64");
	platform = dt_begin_node(&d);
	dt_prop_str(&d, platform, "name", "platform");
	dt_prop_u64(&d, platform, "FSBFrequency", 100000000ULL);
	dt_prop_u64(&d, platform, "TSCFrequency", pi->tsc_hz ? pi->tsc_hz : 1600000000ULL);
	dt_prop_u64(&d, platform, "InitialTSC", pi->initial_tsc);
	{
		u8 sysid[16];
		if (parse_uuid(ri->root_uuid, sysid) != 0) {
			for (i = 0; i < 16; i++)
				sysid[i] = (u8)(0x40 + i);
		}
		dt_prop(&d, platform, "system-id", sysid, 16);
	}
	dt_add_child(&d, efi);
	kcompat = dt_begin_node(&d);
	dt_prop_str(&d, kcompat, "name", "kernel-compatibility");
	dt_prop_u32(&d, kcompat, "x86_64", 1);
	dt_add_child(&d, efi);
	dt_add_child(&d, root);

	if (d.overflow) {
		*out_len = 0;
		return;
	}
	*out_len = d.len;
}

/* ------------------------------------------------------------------ */
/* ring0 callbacks                                                    */
/* ------------------------------------------------------------------ */

static u64 save_and_set_ac(void)
{
	u64 f;
	__asm__ volatile("pushfq\n\tpopq %0" : "=r"(f) : : "memory");
	__asm__ volatile("pushq %0\n\torq $0x40000, (%%rsp)\n\tpopfq" : : "r"(f) : "memory");
	return f;
}

static void flags_restore(u64 flags)
{
	__asm__ volatile("pushq %0\n\tpopfq" : : "r"(flags) : "memory");
}

static void clear_ac(void)
{
	__asm__ volatile("pushfq\n\tandq $-262145, (%%rsp)\n\tpopfq" : : : "memory");
}

struct kexec_args_layout {
	u64 fn;
	u64 arg1;
	u64 arg2;
	u64 arg3;
	u64 arg4;
	u64 arg5;
};

static inline u32 cpuid_leaf1_ebx(void)
{
	u32 a, b, c, d;
	__asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
	return b;
}

static inline u32 cpuid_leaf1_ecx(void)
{
	u32 a, b, c, d;
	__asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
	return c;
}

static u32 cpu_max_phys_bits(void)
{
	u32 a, b, c, d;

	__asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
	                 : "a"(0x80000000U), "c"(0));
	if (a < 0x80000008U)
		return 40;
	__asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
	                 : "a"(0x80000008U), "c"(0));
	a &= 0xffU;
	if (a < 32 || a > 52)
		return 40;
	return a;
}

static inline u64 rdtsc64(void)
{
	u32 lo, hi;
	__asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
	return ((u64)hi << 32) | lo;
}

static inline u64 rdmsr64(u32 msr)
{
	u32 lo, hi;
	__asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
	return ((u64)hi << 32) | lo;
}

static inline void wrmsr64(u32 msr, u64 val)
{
	__asm__ volatile("wrmsr" : : "c"(msr), "a"((u32)val), "d"((u32)(val >> 32)));
}

/*
 * Recursive map bases for the PS4 user CR3. The PML4 self-map slot is a
 * kernel variable on PS4 (KASLR moves it), so the loader probes for it in
 * stage 4 and fills these bases before any page-table access.
 */
static u64 g_self_idx;
static u64 g_rec_pml4_base;
static u64 g_rec_pdpt_base;
static u64 g_rec_pd_base;
static u64 g_rec_pt_base;

static void rec_set_index(u64 s)
{
	g_self_idx = s;
	g_rec_pt_base = 0xffff800000000000ULL | (s << 39);
	g_rec_pd_base = g_rec_pt_base | (s << 30);
	g_rec_pdpt_base = g_rec_pd_base | (s << 21);
	g_rec_pml4_base = g_rec_pdpt_base | (s << 12);
}

static inline u64 *rec_pml4_entry(u64 a)
{
	return (u64 *)(g_rec_pml4_base + a * 8);
}

static inline u64 *rec_pdpt_entry(u64 a, u64 b)
{
	return (u64 *)(g_rec_pdpt_base + a * 0x1000ULL + b * 8);
}

static inline u64 *rec_pd_entry(u64 a, u64 b, u64 c)
{
	return (u64 *)(g_rec_pd_base | (a << 21) | (b << 12) | (c * 8));
}

static inline u64 *rec_pt_entry(u64 a, u64 b, u64 c, u64 d)
{
	return (u64 *)(g_rec_pt_base | (a << 30) | (b << 21) | (c << 12) | (d * 8));
}

static u64 old_translate(u64 va, int *ok)
{
	u64 a = (va >> 39) & 0x1ff;
	u64 b = (va >> 30) & 0x1ff;
	u64 c = (va >> 21) & 0x1ff;
	u64 d = (va >> 12) & 0x1ff;
	u64 e;
	if (a >= 256) {
		*ok = 0;
		return 0;
	}
	e = *rec_pml4_entry(a);
	if (!(e & 1)) { *ok = 0; return 0; }
	e = *rec_pdpt_entry(a, b);
	if (!(e & 1)) { *ok = 0; return 0; }
	if (e & 0x80) {
		*ok = 1;
		return (e & 0x000fffffc0000000ULL) + (va & 0x3fffffffULL);
	}
	e = *rec_pd_entry(a, b, c);
	if (!(e & 1)) { *ok = 0; return 0; }
	if (e & 0x80) {
		*ok = 1;
		return (e & 0x000fffffffe00000ULL) + (va & 0x1fffffULL);
	}
	e = *rec_pt_entry(a, b, c, d);
	if (!(e & 1)) { *ok = 0; return 0; }
	*ok = 1;
	return (e & 0x000ffffffffff000ULL) + (va & 0xfffULL);
}

static u64 old_pte_va(u64 va, u64 **pte_out)
{
	u64 a = (va >> 39) & 0x1ff;
	u64 b = (va >> 30) & 0x1ff;
	u64 c = (va >> 21) & 0x1ff;
	u64 d = (va >> 12) & 0x1ff;
	u64 e;
	if (a >= 256)
		return 0;
	e = *rec_pml4_entry(a);
	if (!(e & 1)) return 0;
	e = *rec_pdpt_entry(a, b);
	if (!(e & 1) || (e & 0x80)) return 0;
	e = *rec_pd_entry(a, b, c);
	if (!(e & 1) || (e & 0x80)) return 0;
	*pte_out = rec_pt_entry(a, b, c, d);
	return 1;
}

static inline void invlpg(u64 va)
{
	__asm__ volatile("invlpg (%0)" : : "r"(va) : "memory");
}

static int old_map_page(void *va, u64 phys, u64 flags, u64 *saved)
{
	u64 *pte = NULL;

	if (!old_pte_va((u64)va, &pte) || !pte)
		return -1;
	*saved = *pte;
	*pte = (phys & 0x000ffffffffff000ULL) | (flags & 0xfffULL);
	invlpg((u64)va);
	return 0;
}

static void old_unmap_page(void *va, u64 saved)
{
	u64 *pte = NULL;

	if (!old_pte_va((u64)va, &pte) || !pte)
		return;
	*pte = saved;
	invlpg((u64)va);
}

#define GPU_MMIO_BASE 0xe4800000ULL

static u8 g_mmio_page[4096] __attribute__((aligned(4096)));
static u8 g_fb_page[4096] __attribute__((aligned(4096)));
/*
 * DCP blocks that respond on PS4: DCP0 (0x1a00), DCP1 (0x1d00), DCP2
 * (0x4000) and DCP4 (0x4600). DCP3 (0x4300) and DCP5 (0x4900) are unpowered;
 * reading them makes the GPU log SRBM timeout errors. DCP0 can hold a small
 * 320x240 plane while the active HDMI plane is on another DCP, so check all
 * four and pick the largest enabled surface.
 */
static const u32 dce_crtc_offsets[4] = { 0x0, 0x300, 0x2600, 0x2c00 };

static u32 fb_reg_read(u32 reg)
{
	u64 off = (u64)reg * 4;
	u64 page = off & ~0xfffULL;
	u32 poff = (u32)(off & 0xfff);
	u64 saved;
	u32 v;

	if (old_map_page(g_mmio_page, GPU_MMIO_BASE + page, 0x1fULL, &saved) != 0)
		return 0xffffffffU;
	v = *(volatile u32 *)(g_mmio_page + poff);
	old_unmap_page(g_mmio_page, saved);
	return v;
}

static void fb_reg_write(u32 reg, u32 val)
{
	u64 off = (u64)reg * 4;
	u64 page = off & ~0xfffULL;
	u32 poff = (u32)(off & 0xfff);
	u64 saved;

	if (old_map_page(g_mmio_page, GPU_MMIO_BASE + page, 0x1fULL, &saved) != 0)
		return;
	*(volatile u32 *)(g_mmio_page + poff) = val;
	old_unmap_page(g_mmio_page, saved);
}

static void fb_probe(struct probe_info *out)
{
	int c;
	u64 best_area = 0;

	out->fb_valid = 0;
	for (c = 0; c < (int)(sizeof(dce_crtc_offsets) / sizeof(dce_crtc_offsets[0])); c++) {
		u32 off = dce_crtc_offsets[c];
		u32 en = fb_reg_read(0x1a00 + off);
		u32 ctl, xe, ye, pitch;
		u64 area, bytes, pbase, ibase, base;
		u32 plo, phi, ilo, ihi;

		if (c < 4)
			out->fb_cand_en[c] = en;
		if (en == 0xffffffffU)
			continue;
		ctl = fb_reg_read(0x1a01 + off);
		xe = fb_reg_read(0x1a0d + off) & 0x7fffU;
		ye = fb_reg_read(0x1a0e + off) & 0x7fffU;
		pitch = fb_reg_read(0x1a06 + off) & 0x7fffU;
		plo = fb_reg_read(0x1a04 + off);
		phi = fb_reg_read(0x1a07 + off);
		ilo = fb_reg_read(0x1a13 + off);
		ihi = fb_reg_read(0x1a18 + off);
		if (c < 4) {
			out->fb_cand_geom[c] = (u64)xe | ((u64)ye << 16) | ((u64)pitch << 32);
			out->fb_cand_addr[c] = (u64)plo | ((u64)ilo << 32);
		}
		/*
		 * GRPH_ENABLE can be clear when the OS blanks the plane, but the
		 * geometry and surface address can still be valid. Take over the
		 * plane and enable it in that case too.
		 */
		if (xe < 640 || ye < 480 || xe > 4096 || ye > 4096)
			continue;
		if (pitch < xe || pitch > 4096)
			continue;
		area = (u64)xe * ye;
		if (area <= best_area)
			continue;
		bytes = (u64)pitch * 4 * ye;
		if (bytes == 0 || bytes > 0x10000000ULL)
			continue;
		pbase = ((u64)(phi & 0xffU) << 32) | (u64)(plo & ~0xffU);
		ibase = ((u64)(ihi & 0xffU) << 32) | (u64)(ilo & ~0xffU);
		base = 0;
		if ((ibase & 0xfffULL) == 0 && ibase >= 0x100000ULL &&
		    ibase + bytes <= 0x100000000ULL)
			base = ibase;
		else if ((pbase & 0xfffULL) == 0 && pbase >= 0x100000ULL &&
		         pbase + bytes <= 0x100000000ULL)
			base = pbase;
		if (!base)
			continue;
		best_area = area;
		out->fb_base = base;
		out->fb_bytes = bytes;
		out->fb_width = xe;
		out->fb_height = ye;
		out->fb_pitch = pitch;
		out->fb_crtc_offset = off;
		out->fb_valid = 1;
		out->fb_raw_en = en;
		out->fb_raw_ctl = ctl;
		out->fb_raw_xe = xe;
		out->fb_raw_ye = ye;
		out->fb_raw_pitch = pitch;
		out->fb_raw_plo = plo;
		out->fb_raw_phi = phi;
		out->fb_raw_ilo = ilo;
		out->fb_raw_ihi = ihi;
		out->crtc_ctl = fb_reg_read(0x1b9c + off);
	}
}

/*
 * Page-fault-safe probe for the recursive PML4 self-map slot. The slot is
 * not fixed on PS4, and a wrong kernel read is a fatal trap, so install a
 * small IDT that sends vector 14 to a handler which skips the bad load.
 */
struct idtr64 {
	u16 limit;
	u64 base;
} __attribute__((packed));

static volatile u64 g_pf_resume __attribute__((used));
static volatile u32 g_pf_caught __attribute__((used));
static volatile u64 g_pf_cr2 __attribute__((used));
static volatile u64 g_pf_err __attribute__((used));
static struct idtr64 g_old_idtr;
static struct idtr64 g_new_idtr;
static u8 g_idt[4096] __attribute__((aligned(16)));

extern void ps4_pf_isr(void) __attribute__((visibility("hidden")));

__asm__(
".pushsection .text\n"
".global ps4_pf_isr\n"
".hidden ps4_pf_isr\n"
".type ps4_pf_isr,@function\n"
"ps4_pf_isr:\n"
"\tpushq %rax\n"
"\tpushq %rcx\n"
"\tpushq %rdx\n"
"\tpushq %rsi\n"
"\tpushq %rdi\n"
"\tpushq %r8\n"
"\tpushq %r9\n"
"\tpushq %r10\n"
"\tpushq %r11\n"
"\tmovq %cr2, %rax\n"
"\tmovq %rax, g_pf_cr2(%rip)\n"
"\tmovq 72(%rsp), %rax\n"
"\tmovq %rax, g_pf_err(%rip)\n"
"\tmovq g_pf_resume(%rip), %rax\n"
"\tmovq %rax, 80(%rsp)\n"
"\tincl g_pf_caught(%rip)\n"
"\tpopq %r11\n"
"\tpopq %r10\n"
"\tpopq %r9\n"
"\tpopq %r8\n"
"\tpopq %rdi\n"
"\tpopq %rsi\n"
"\tpopq %rdx\n"
"\tpopq %rcx\n"
"\tpopq %rax\n"
"\taddq $8, %rsp\n"
"\tiretq\n"
".size ps4_pf_isr, . - ps4_pf_isr\n"
".popsection\n"
);

static int pf_probe_begin(void)
{
	u64 base, n, i;
	u64 handler = (u64)&ps4_pf_isr;
	u8 *e;

	__asm__ volatile("sidt %0" : "=m"(g_old_idtr));
	if (g_old_idtr.limit < 14 * 16 + 15)
		return -1;
	base = g_old_idtr.base;
	n = (u64)g_old_idtr.limit + 1;
	if (n > sizeof(g_idt))
		n = sizeof(g_idt);
	for (i = 0; i < sizeof(g_idt); i++)
		g_idt[i] = 0;
	for (i = 0; i < n; i++)
		g_idt[i] = ((const u8 *)base)[i];
	e = g_idt + 14 * 16;
	/* Keep the kernel code selector from the old page-fault gate. */
	e[0] = (u8)(handler & 0xff);
	e[1] = (u8)((handler >> 8) & 0xff);
	e[2] = g_idt[14 * 16 + 2];
	e[3] = g_idt[14 * 16 + 3];
	e[4] = 0;
	e[5] = 0x8e;
	e[6] = (u8)((handler >> 16) & 0xff);
	e[7] = (u8)((handler >> 24) & 0xff);
	e[8] = (u8)((handler >> 32) & 0xff);
	e[9] = (u8)((handler >> 40) & 0xff);
	e[10] = (u8)((handler >> 48) & 0xff);
	e[11] = (u8)((handler >> 56) & 0xff);
	e[12] = 0;
	e[13] = 0;
	e[14] = 0;
	e[15] = 0;
	g_new_idtr.limit = (u16)(sizeof(g_idt) - 1);
	g_new_idtr.base = (u64)g_idt;
	__asm__ volatile("lidt %0" : : "m"(g_new_idtr) : "memory");
	return 0;
}

static void pf_probe_end(void)
{
	g_pf_resume = 0;
	__asm__ volatile("lidt %0" : : "m"(g_old_idtr) : "memory");
}

static int safe_read64(u64 va, u64 *out)
{
	u64 val = 0;
	u64 fault = 0;

	g_pf_resume = 0;
	g_pf_caught = 0;
	__asm__ volatile(
		"movq $0, %[fault]\n\t"
		"leaq 1f(%%rip), %%rax\n\t"
		"movq %%rax, %[resume]\n\t"
		"movq (%[addr]), %[val]\n\t"
		"jmp 2f\n\t"
		"1:\n\t"
		"movq $1, %[fault]\n\t"
		"xorl %%eax, %%eax\n\t"
		"movq %%rax, %[val]\n\t"
		"2:\n\t"
		: [val] "=&r"(val), [fault] "=&r"(fault), [resume] "=m"(g_pf_resume)
		: [addr] "r"(va)
		: "rax", "memory");
	g_pf_resume = 0;
	if (fault)
		return -1;
	*out = val;
	return 0;
}

static u64 pf_find_self_map(u64 cr3)
{
	u64 cr3_pfn = cr3 & 0x000ffffffffff000ULL;
	u64 s;

	if (pf_probe_begin() != 0)
		return 0;
	__asm__ volatile("cli" ::: "memory");
	for (s = 256; s < 512; s++) {
		u64 va, val;
		va = 0xffff800000000000ULL | (s << 39) | (s << 30) |
		     (s << 21) | (s << 12);
		va += s * 8;
		if (safe_read64(va, &val) == 0 && (val & 1) &&
		    (val & 0x000ffffffffff000ULL) == cr3_pfn) {
			pf_probe_end();
			return s;
		}
	}
	pf_probe_end();
	return 0;
}

static long probe_cb(u64 td, struct kexec_args_layout *args)
{
	u64 flags;
	struct probe_info *out;
	u64 stage;
	u32 ebx, ecx;
	(void)td;
	flags = save_and_set_ac();
	out = (struct probe_info *)args->arg1;
	stage = args->arg2;
	if (stage >= 2)
		g_in_ring0 = 1;
	if (stage == 2)
		memset(out, 0, sizeof(*out));
	if (stage >= 3) {
		u64 cr3;
		ebx = cpuid_leaf1_ebx();
		ecx = cpuid_leaf1_ecx();
		out->apic_id = (ebx >> 24) & 0xff;
		out->x2apic = (ecx >> 21) & 1;
		out->maxphy = cpu_max_phys_bits();
		out->apic_base = rdmsr64(0x1b);
		out->mtrr_def = rdmsr64(0x2ff);
		out->mtrr_cap = rdmsr64(0xfe);
		{
			u32 a, b, c, d;
			__asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0), "c"(0));
			if (a >= 0x16) {
				__asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x16), "c"(0));
				if (a)
					out->tsc_hz = (u64)a * 1000000ULL;
			}
		}
		if (!out->tsc_hz)
			out->tsc_hz = 1600000000ULL;
		out->initial_tsc = rdtsc64();
		__asm__ volatile("mov %%cr4, %0" : "=r"(out->cr4));
		__asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
		out->cr3 = cr3;
	}
	if (stage == 4) {
		u64 self = pf_find_self_map(out->cr3);
		if (self)
			rec_set_index(self);
		out->self_idx = self;
		out->rec_ok = self ? 1 : 0;
	}
	if (stage >= 5 && g_self_idx) {
		/* UART scratch probe with a temporary old-CR3 PTE remap. */
		static u8 uart_scratch[4096] __attribute__((aligned(4096)));
		u64 *pte = NULL;
		u64 va = (u64)uart_scratch;
		static const u64 bases[2] = { 0xd0340000ULL, 0xc890e000ULL };
		int bi;
		if (old_pte_va(va, &pte) && pte) {
			u64 saved = *pte;
			for (bi = 0; bi < 2; bi++) {
				u64 phys = bases[bi];
				volatile u32 *scr;
				u64 entry = (phys & 0x000ffffffffff000ULL) | 0x1bULL;
				*pte = entry;
				invlpg(va);
				scr = (volatile u32 *)(uart_scratch + 0x1c);
				*scr = 0x5a;
				if (*scr == 0x5a) {
					*scr = 0xa5;
					if (*scr == 0xa5) {
						out->uart_base = bases[bi];
						break;
					}
				}
				(void)phys;
			}
			*pte = saved;
			invlpg(va);
		}
	}
	if (stage >= 6 && g_self_idx)
		fb_probe(out);
	if (stage >= 2)
		g_in_ring0 = 0;
	flags_restore(flags);
	return 0;
}

/* ------------------------------------------------------------------ */
/* framebuffer console                                                */
/* ------------------------------------------------------------------ */

/* Clean-room 5x7 ASCII glyphs, one byte per row, bit 4 is the left pixel. */
static const u8 g_font5x7[64][7] = {
	{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, /* space */
	{ 0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04 }, /* ! */
	{ 0x0a, 0x0a, 0x0a, 0x00, 0x00, 0x00, 0x00 }, /* " */
	{ 0x0a, 0x0a, 0x1f, 0x0a, 0x1f, 0x0a, 0x0a }, /* # */
	{ 0x04, 0x0f, 0x14, 0x0e, 0x05, 0x1e, 0x04 }, /* $ */
	{ 0x19, 0x1a, 0x02, 0x04, 0x08, 0x0b, 0x13 }, /* % */
	{ 0x0c, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0d }, /* & */
	{ 0x04, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00 }, /* ' */
	{ 0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02 }, /* ( */
	{ 0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08 }, /* ) */
	{ 0x00, 0x04, 0x15, 0x0e, 0x15, 0x04, 0x00 }, /* * */
	{ 0x00, 0x04, 0x04, 0x1f, 0x04, 0x04, 0x00 }, /* + */
	{ 0x00, 0x00, 0x00, 0x00, 0x04, 0x04, 0x08 }, /* , */
	{ 0x00, 0x00, 0x00, 0x1f, 0x00, 0x00, 0x00 }, /* - */
	{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x06 }, /* . */
	{ 0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10 }, /* / */
	{ 0x0e, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0e }, /* 0 */
	{ 0x04, 0x0c, 0x04, 0x04, 0x04, 0x04, 0x0e }, /* 1 */
	{ 0x0e, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1f }, /* 2 */
	{ 0x1f, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0e }, /* 3 */
	{ 0x02, 0x06, 0x0a, 0x12, 0x1f, 0x02, 0x02 }, /* 4 */
	{ 0x1f, 0x10, 0x1e, 0x01, 0x01, 0x11, 0x0e }, /* 5 */
	{ 0x06, 0x08, 0x10, 0x1e, 0x11, 0x11, 0x0e }, /* 6 */
	{ 0x1f, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 }, /* 7 */
	{ 0x0e, 0x11, 0x11, 0x0e, 0x11, 0x11, 0x0e }, /* 8 */
	{ 0x0e, 0x11, 0x11, 0x0f, 0x01, 0x02, 0x0c }, /* 9 */
	{ 0x00, 0x06, 0x06, 0x00, 0x06, 0x06, 0x00 }, /* : */
	{ 0x00, 0x06, 0x06, 0x00, 0x06, 0x04, 0x08 }, /* ; */
	{ 0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02 }, /* < */
	{ 0x00, 0x00, 0x1f, 0x00, 0x1f, 0x00, 0x00 }, /* = */
	{ 0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08 }, /* > */
	{ 0x0e, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04 }, /* ? */
	{ 0x0e, 0x11, 0x17, 0x15, 0x17, 0x10, 0x0e }, /* @ */
	{ 0x0e, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11 }, /* A */
	{ 0x1e, 0x11, 0x11, 0x1e, 0x11, 0x11, 0x1e }, /* B */
	{ 0x0e, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0e }, /* C */
	{ 0x1c, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1c }, /* D */
	{ 0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x1f }, /* E */
	{ 0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x10 }, /* F */
	{ 0x0e, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0f }, /* G */
	{ 0x11, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11 }, /* H */
	{ 0x0e, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0e }, /* I */
	{ 0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0c }, /* J */
	{ 0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11 }, /* K */
	{ 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1f }, /* L */
	{ 0x11, 0x1b, 0x15, 0x15, 0x11, 0x11, 0x11 }, /* M */
	{ 0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11 }, /* N */
	{ 0x0e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e }, /* O */
	{ 0x1e, 0x11, 0x11, 0x1e, 0x10, 0x10, 0x10 }, /* P */
	{ 0x0e, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0d }, /* Q */
	{ 0x1e, 0x11, 0x11, 0x1e, 0x14, 0x12, 0x11 }, /* R */
	{ 0x0f, 0x10, 0x10, 0x0e, 0x01, 0x01, 0x1e }, /* S */
	{ 0x1f, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 }, /* T */
	{ 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e }, /* U */
	{ 0x11, 0x11, 0x11, 0x11, 0x11, 0x0a, 0x04 }, /* V */
	{ 0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0a }, /* W */
	{ 0x11, 0x11, 0x0a, 0x04, 0x0a, 0x11, 0x11 }, /* X */
	{ 0x11, 0x11, 0x0a, 0x04, 0x04, 0x04, 0x04 }, /* Y */
	{ 0x1f, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1f }, /* Z */
	{ 0x0e, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0e }, /* [ */
	{ 0x10, 0x08, 0x08, 0x04, 0x02, 0x02, 0x01 }, /* \ */
	{ 0x0e, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0e }, /* ] */
	{ 0x04, 0x0a, 0x11, 0x00, 0x00, 0x00, 0x00 }, /* ^ */
	{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1f }, /* _ */
};

static u32 fb_font_index(char ch)
{
	u8 c = (u8)ch;

	if (c >= 'a' && c <= 'z')
		c = (u8)(c - ('a' - 'A'));
	if (c < 0x20 || c > 0x5f)
		c = '?';
	return (u32)(c - 0x20);
}

static void fb_write_phys(u64 phys, const u8 *src, u32 len)
{
	while (len) {
		u64 page = phys & ~0xfffULL;
		u32 off = (u32)(phys & 0xfff);
		u32 n = 4096 - off;
		u64 saved;

		if (n > len)
			n = len;
		if (old_map_page(g_fb_page, page, 0x1fULL, &saved) != 0)
			return;
		memcpy(g_fb_page + off, src, n);
		old_unmap_page(g_fb_page, saved);
		phys += n;
		src += n;
		len -= n;
	}
}

static void fb_clear_screen(u64 base, u32 rowbytes, u32 height, u32 color)
{
	u64 total = (u64)rowbytes * height;
	u64 off;

	for (off = 0; off < total; off += 4096) {
		u64 saved;
		u32 n = (u32)((total - off) > 4096 ? 4096 : (total - off));
		u32 i;
		u32 words = n >> 2;

		if (old_map_page(g_fb_page, base + off, 0x1fULL, &saved) != 0)
			return;
		for (i = 0; i < words; i++)
			*(u32 *)(g_fb_page + (i << 2)) = color;
		for (i = words << 2; i < n; i++)
			g_fb_page[i] = (u8)color;
		old_unmap_page(g_fb_page, saved);
	}
}

static void fb_draw_glyph(const struct probe_info *pi, u32 x, u32 y, char ch,
                          u32 scale, u32 fg, u32 bg)
{
	u32 px[10];
	u32 rowbytes = pi->fb_pitch * 4;
	u32 idx = fb_font_index(ch);
	u32 r, sx, dx, sy;

	for (r = 0; r < 7; r++) {
		u8 bits = g_font5x7[idx][r];

		for (sx = 0; sx < 5; sx++) {
			u32 color = (bits & (1U << (4 - sx))) ? fg : bg;
			for (dx = 0; dx < scale; dx++)
				px[sx * scale + dx] = color;
		}
		for (sy = 0; sy < scale; sy++) {
			u64 row = (u64)(y + r * scale + sy);
			u64 phys = pi->fb_base + row * rowbytes + (u64)x * 4;
			fb_write_phys(phys, (const u8 *)px, 5 * scale * 4);
		}
	}
}

static void fb_paint_log(void)
{
	const struct probe_info *pi = &g_probe;
	const u32 bg = 0x00101820U;
	const u32 fg = 0x00e8f0f8U;
	u32 scale, cw, ch, mx, my, cols, rows, row, col, total, skip, i;

	if (!pi->fb_valid)
		return;
	scale = pi->fb_height >= 720 ? 2 : 1;
	cw = 6 * scale;
	ch = 8 * scale;
	mx = 8 * scale;
	my = 8 * scale;
	if (pi->fb_width <= 2 * mx + cw || pi->fb_height <= 2 * my + ch) {
		mx = 0;
		my = 0;
	}
	cols = (pi->fb_width - 2 * mx) / cw;
	rows = (pi->fb_height - 2 * my) / ch;
	if (cols == 0 || rows == 0)
		return;

	fb_clear_screen(pi->fb_base, pi->fb_pitch * 4, pi->fb_height, bg);

	row = 0;
	col = 0;
	for (i = 0; i < g_log_len; i++) {
		char c = g_log[i];
		if (c == '\r')
			continue;
		if (c == '\n') {
			row++;
			col = 0;
			continue;
		}
		if (c == '\t') {
			col = (col + 4) & ~3U;
			if (col >= cols) {
				row++;
				col = 0;
			}
			continue;
		}
		if (col >= cols) {
			row++;
			col = 0;
		}
		col++;
	}
	total = row + 1;
	skip = total > rows ? total - rows : 0;

	row = 0;
	col = 0;
	for (i = 0; i < g_log_len; i++) {
		char c = g_log[i];
		if (c == '\r')
			continue;
		if (c == '\n') {
			row++;
			col = 0;
			continue;
		}
		if (c == '\t') {
			col = (col + 4) & ~3U;
			if (col >= cols) {
				row++;
				col = 0;
			}
			continue;
		}
		if (col >= cols) {
			row++;
			col = 0;
		}
		if (row >= skip && row - skip < rows)
			fb_draw_glyph(pi, mx + col * cw, my + (row - skip) * ch, c, scale, fg, bg);
		col++;
	}
	__asm__ volatile("mfence" ::: "memory");
}

static void fb_wait_scanout(const struct probe_info *pi)
{
	u32 off = pi->fb_crtc_offset;
	u64 target = pi->fb_base & ~0xffULL;
	u64 hz = pi->tsc_hz ? pi->tsc_hz : 1600000000ULL;
	u64 start = rdtsc64();

	while (rdtsc64() - start < hz / 5) {
		u64 inuse = (((u64)fb_reg_read(0x1a18 + off) & 0xffULL) << 32) |
		    ((u64)fb_reg_read(0x1a13 + off) & ~0xffULL);
		if (inuse == target)
			return;
	}
}

static void fb_takeover(const struct probe_info *pi)
{
	u32 off = pi->fb_crtc_offset;
	u64 base = pi->fb_base;
	u32 width = pi->fb_width;
	u32 height = pi->fb_height;
	u32 pitch = pi->fb_pitch;
	u32 ctl;

	ctl = fb_reg_read(0x1a01 + off);
	fb_reg_write(0x1a11 + off, fb_reg_read(0x1a11 + off) | (1U << 16));
	fb_reg_write(0x1a12 + off, 0);
	fb_reg_write(0x1a07 + off, (u32)(base >> 32));
	fb_reg_write(0x1a08 + off, (u32)(base >> 32));
	fb_reg_write(0x1a04 + off, (u32)base & ~0xffU);
	fb_reg_write(0x1a05 + off, (u32)base & ~0xffU);
	fb_reg_write(0x1a01 + off, 2U | (1U << 20) | (ctl & (0x1fU << 24)));
	fb_reg_write(0x1a03 + off, 0);
	fb_reg_write(0x1a09 + off, 0);
	fb_reg_write(0x1a0a + off, 0);
	fb_reg_write(0x1a0b + off, 0);
	fb_reg_write(0x1a0c + off, 0);
	fb_reg_write(0x1a0d + off, width);
	fb_reg_write(0x1a0e + off, height);
	fb_reg_write(0x1a06 + off, pitch);
	fb_reg_write(0x1a00 + off, fb_reg_read(0x1a00 + off) | 1U);
	fb_reg_write(0x1a1c + off, 0);
	fb_reg_write(0x1a11 + off, fb_reg_read(0x1a11 + off) & ~(1U << 16));
	fb_reg_write(0x1bbe + off, 0);
	fb_reg_write(0x1bbd + off, 0);
	__asm__ volatile("mfence" ::: "memory");
	fb_wait_scanout(pi);
}

static void fb_fill_rect(u32 x, u32 y, u32 w, u32 h, u32 color)
{
	const struct probe_info *pi = &g_probe;
	u32 px[64];
	u32 rowbytes = pi->fb_pitch * 4;
	u32 i, r;

	if (!pi->fb_valid || w == 0 || h == 0 || w > 64 ||
	    x + w > pi->fb_width || y + h > pi->fb_height)
		return;
	for (i = 0; i < w; i++)
		px[i] = color;
	for (r = 0; r < h; r++)
		fb_write_phys(pi->fb_base + (u64)(y + r) * rowbytes + (u64)x * 4,
		    (const u8 *)px, w * 4);
	__asm__ volatile("mfence" ::: "memory");
}

static void fb_stage_mark(int stage)
{
	u32 x, y;

	if (!g_probe.fb_valid || !g_fb_shown || stage < 0)
		return;
	x = 8 + (u32)stage * 20;
	y = g_probe.fb_height > 24 ? g_probe.fb_height - 24 : 0;
	fb_fill_rect(x, y, 16, 16, 0x00ff3030U);
}

static void fb_takeover_and_paint(void)
{
	if (!g_probe.fb_valid)
		return;
	g_fb_shown = 1;
	fb_takeover(&g_probe);
	fb_paint_log();
}

/*
 * Orbis leaves the PS4 AMD IOMMU (00:00.2) translating southbridge DMA
 * through its own page tables.  A kexec'd kernel does not own those tables,
 * so xHCI ring accesses fault with a host system error unless translation is
 * switched off first, following the IOMMU disable sequence of ps4-kexec
 * (fail0verflow, BSD-2-Clause).
 */
static void disable_ps4_iommu(void)
{
	u64 saved;
	volatile u64 *ctl;

	if (old_map_page(g_mmio_page, 0xfc000000ULL, 0x1fULL, &saved) != 0)
		return;
	ctl = (volatile u64 *)(g_mmio_page + 0x18);
	*ctl = *ctl & ~1ULL;
	__asm__ volatile("mfence" ::: "memory");
	old_unmap_page(g_mmio_page, saved);
}

static inline u16 ps4_inw(u16 port)
{
	u16 v;
	__asm__ volatile("inw %1, %0" : "=a"(v) : "d"(port));
	return v;
}

static inline void ps4_outw(u16 port, u16 v)
{
	__asm__ volatile("outw %0, %1" : : "a"(v), "d"(port));
}

static inline u32 ps4_inl(u16 port)
{
	u32 v;
	__asm__ volatile("inl %1, %0" : "=a"(v) : "d"(port));
	return v;
}

static inline void ps4_outl(u16 port, u32 v)
{
	__asm__ volatile("outl %0, %1" : : "a"(v), "d"(port));
}

static u32 ps4_pci_read32(u8 bus, u8 dev, u8 fn, u8 off)
{
	u32 addr = 0x80000000U | ((u32)bus << 16) | ((u32)dev << 11) |
	           ((u32)fn << 8) | ((u32)off & 0xfcU);
	ps4_outl(0xcf8, addr);
	return ps4_inl(0xcfc);
}

static u16 ps4_pci_read16(u8 bus, u8 dev, u8 fn, u8 off)
{
	u32 addr = 0x80000000U | ((u32)bus << 16) | ((u32)dev << 11) |
	           ((u32)fn << 8) | ((u32)off & 0xfcU);
	ps4_outl(0xcf8, addr);
	return ps4_inw((u16)(0xcfc + (off & 2)));
}

static void ps4_pci_write16(u8 bus, u8 dev, u8 fn, u8 off, u16 val)
{
	u32 addr = 0x80000000U | ((u32)bus << 16) | ((u32)dev << 11) |
	           ((u32)fn << 8) | ((u32)off & 0xfcU);
	ps4_outl(0xcf8, addr);
	ps4_outw((u16)(0xcfc + (off & 2)), val);
}

static void ps4_delay_loop(int n)
{
	for (volatile int i = 0; i < n; i++)
		__asm__ volatile("pause");
}

/*
 * Orbis runs the HD-Audio controller (00:01.1, HD-Audio class 0x0403) with
 * an active stream.  kexec does not stop that DMA, so the codec keeps
 * repeating the last buffer and the TV plays a constant tone.  Stop every
 * stream, hold the controller in reset, then turn off its bus master and
 * memory decode.  The GPU display on 00:01.0 is a different function and is
 * not touched.
 */
static void silence_ps4_hda(void)
{
	unsigned dev, fn, n;

	for (dev = 0; dev < 32; dev++) {
		for (fn = 0; fn < 8; fn++) {
			u32 id, cls, bar, cmd;
			u64 mmio;
			u64 saved;
			volatile u8 *hda;
			u16 gcap;
			int i;

			id = ps4_pci_read32(0, (u8)dev, (u8)fn, 0x00);
			if ((id & 0xffffU) == 0xffffU)
				continue;
			cls = ps4_pci_read32(0, (u8)dev, (u8)fn, 0x08) >> 8;
			if ((cls >> 16) != 0x04U || ((cls >> 8) & 0xffU) != 0x03U)
				continue;
			bar = ps4_pci_read32(0, (u8)dev, (u8)fn, 0x10);
			if (bar & 1U)
				continue;
			mmio = (u64)(bar & ~0x0fU);
			if ((bar & 0x6U) == 0x4U)
				mmio |= (u64)ps4_pci_read32(0, (u8)dev, (u8)fn, 0x14) << 32;
			if (!mmio || (mmio & 0xfffULL) + 0x280ULL > 4096ULL)
				continue;
			if (old_map_page(g_mmio_page, mmio & ~0xfffULL, 0x1fULL, &saved) != 0)
				continue;
			hda = g_mmio_page + (mmio & 0xfffULL);
			gcap = *(volatile u16 *)(hda + 0x00);
			if (gcap != 0xffffU) {
				for (n = 0; n < 16; n++) {
					unsigned so = 0x80U + n * 0x20U;
					u8 ctl = hda[so];

					if (ctl == 0 || ctl == 0xff)
						continue;
					/* clear DMA start and stream interrupt enable */
					hda[so] = (u8)(ctl & ~0x06U);
					hda[so + 3] = 0x1c; /* write 1 to clear stream status */
					/* stream reset: assert, wait, clear, wait */
					hda[so] = (u8)((hda[so] & ~0x06U) | 0x01U);
					for (i = 0; i < 1000; i++) {
						if (hda[so] & 0x01U)
							break;
					}
					hda[so] = (u8)(hda[so] & ~0x01U);
					for (i = 0; i < 1000; i++) {
						if (!(hda[so] & 0x01U))
							break;
					}
					ps4_delay_loop(1000);
				}
				/* disable interrupts and CORB/RIRB DMA */
				*(volatile u32 *)(hda + 0x20) = 0;
				hda[0x4c] = 0;
				hda[0x5c] = 0;
				/* hold the controller in reset (GCTL.CRST = 0) */
				*(volatile u32 *)(hda + 0x08) =
					*(volatile u32 *)(hda + 0x08) & ~1U;
				for (i = 0; i < 1000; i++) {
					if (!(*(volatile u32 *)(hda + 0x08) & 1U))
						break;
				}
			}
			__asm__ volatile("mfence" ::: "memory");
			old_unmap_page(g_mmio_page, saved);
			/* stop bus mastering and memory decode on this function */
			cmd = ps4_pci_read16(0, (u8)dev, (u8)fn, 0x04);
			ps4_pci_write16(0, (u8)dev, (u8)fn, 0x04, (u16)(cmd & ~0x6U));
		}
	}
}

static void stop_other_cpus_early(void)
{
	u64 apic_base = rdmsr64(0x1b);
	u64 icr = 0x000c4500ULL;

	if ((apic_base & (1ULL << 10)) && g_probe.x2apic) {
		wrmsr64(0x830, icr);
	} else {
		u64 saved;
		u64 apic_phys = apic_base & 0x000ffffffffff000ULL;
		if (old_map_page(g_mmio_page, apic_phys, 0x1fULL, &saved) == 0) {
			volatile u32 *icr_low = (volatile u32 *)(g_mmio_page + 0x300);
			volatile u32 *icr_high = (volatile u32 *)(g_mmio_page + 0x310);
			int i;
			*icr_high = 0;
			*icr_low = (u32)icr;
			for (i = 0; i < 1000000; i++) {
				if (!(*icr_low & (1U << 12)))
					break;
			}
			old_unmap_page(g_mmio_page, saved);
		}
	}
	for (volatile int i = 0; i < 2000000; i++)
		__asm__ volatile("pause");
}

static long fb_fatal_cb(u64 td, struct kexec_args_layout *args)
{
	u64 flags;
	(void)td;
	(void)args;
	flags = save_and_set_ac();
	g_in_ring0 = 1;
	(void)flags;
	__asm__ volatile("cli" : : : "memory");
	stop_other_cpus_early();
	silence_ps4_hda();
	fb_takeover_and_paint();
	for (;;)
		__asm__ volatile("pause");
	return 0;
}

static void show_fatal_screen(void)
{
	if (g_in_ring0 || g_fb_shown || !g_probe.fb_valid)
		return;
	g_fb_shown = 1;
	(void)sys_kexec((u64)&fb_fatal_cb, 0, 0, 0, 0, 0);
}

/* ------------------------------------------------------------------ */
/* physical page allocator and page-table helpers for the transition  */
/* ------------------------------------------------------------------ */

static u8 page_used[131072] __attribute__((aligned(4096))); /* 1M bits = 4GB / 4KB */
static u64 alloc_cursor;
static u64 alloc_limit;

static u64 scratch_pdpt[512] __attribute__((aligned(4096)));
static u64 scratch_pd[512] __attribute__((aligned(4096)));
static u64 scratch_pt[512] __attribute__((aligned(4096)));
static u64 scratch_base;
static u64 scratch_pdpt_phys, scratch_pd_phys, scratch_pt_phys;

static void mark_used_phys(u64 phys)
{
	u64 p = phys >> 12;
	if (phys < HIGH_BASE || phys >= HIGH_LIMIT)
		return;
	p = (phys - HIGH_BASE) >> 12;
	if (p < 0x100000)
		page_used[p >> 3] |= (u8)(1U << (p & 7));
}

static int phys_used(u64 phys)
{
	u64 p = (phys - HIGH_BASE) >> 12;
	if (phys < HIGH_BASE || phys >= HIGH_LIMIT)
		return 0;
	if (p >= 0x100000)
		return 0;
	return (page_used[p >> 3] >> (p & 7)) & 1;
}

static u64 alloc_page(void)
{
	while (alloc_cursor < alloc_limit) {
		u64 phys = alloc_cursor;
		alloc_cursor += 0x1000;
		if (!phys_used(phys)) {
			mark_used_phys(phys);
			return phys;
		}
	}
	return 0;
}

static void mark_old_pages(void)
{
	u64 l4, l3, l2, l1;
	for (l4 = 0; l4 < 256; l4++) {
		u64 e4 = *rec_pml4_entry(l4);
		if (!(e4 & 1))
			continue;
		mark_used_phys(e4 & 0x000ffffffffff000ULL);
		for (l3 = 0; l3 < 512; l3++) {
			u64 e3 = *rec_pdpt_entry(l4, l3);
			if (!(e3 & 1))
				continue;
			if (e3 & 0x80) {
				u64 base = e3 & 0x000fffffc0000000ULL;
				u64 k;
				for (k = 0; k < 0x40000000ULL; k += 0x1000)
					mark_used_phys(base + k);
				continue;
			}
			mark_used_phys(e3 & 0x000ffffffffff000ULL);
			for (l2 = 0; l2 < 512; l2++) {
				u64 e2 = *rec_pd_entry(l4, l3, l2);
				if (!(e2 & 1))
					continue;
				if (e2 & 0x80) {
					u64 base = e2 & 0x000fffffffe00000ULL;
					u64 k;
					for (k = 0; k < 0x200000ULL; k += 0x1000)
						mark_used_phys(base + k);
					continue;
				}
				mark_used_phys(e2 & 0x000ffffffffff000ULL);
				for (l1 = 0; l1 < 512; l1++) {
					u64 e1 = *rec_pt_entry(l4, l3, l2, l1);
					if (e1 & 1)
						mark_used_phys(e1 & 0x000ffffffffff000ULL);
				}
			}
		}
	}
}

static u64 *scratch_map_slot(u64 slot, u64 phys)
{
	scratch_pt[slot] = (phys & 0x000ffffffffff000ULL) | 0x3ULL;
	invlpg(scratch_base + slot * 0x1000);
	return (u64 *)(scratch_base + slot * 0x1000);
}

static void copy_page_to_phys(u64 phys, const void *src, u64 len)
{
	u8 *dst = (u8 *)scratch_map_slot(0, phys);
	if (len > 4096)
		len = 4096;
	memcpy(dst, src, len);
}

static void zero_phys_page(u64 phys)
{
	u8 *p = (u8 *)scratch_map_slot(0, phys);
	memset(p, 0, 4096);
}

static void write_u64_phys(u64 phys, u64 off, u64 val)
{
	u64 page = phys & ~0xfffULL;
	u64 *p = scratch_map_slot(0, page);
	*(u64 *)((u8 *)p + (phys & 0xfff) + off) = val;
}

static u64 new_alloc_table(void)
{
	u64 phys = alloc_page();
	if (!phys)
		spin_forever();
	zero_phys_page(phys);
	return phys;
}

/* map one 4KB page in the new PML4; allocate missing intermediate tables */
static void new_map_page(u64 pml4_phys, u64 va, u64 pa, u64 flags)
{
	u64 l4 = (va >> 39) & 0x1ff;
	u64 l3 = (va >> 30) & 0x1ff;
	u64 l2 = (va >> 21) & 0x1ff;
	u64 l1 = (va >> 12) & 0x1ff;
	u64 pdpt_phys, pd_phys, pt_phys;
	u64 *t;

	/* read PML4 entry */
	t = scratch_map_slot(10, pml4_phys);
	if ((t[l4] & 1) == 0) {
		pdpt_phys = new_alloc_table();
		t = scratch_map_slot(10, pml4_phys);
		t[l4] = pdpt_phys | 0x3ULL;
	} else {
		pdpt_phys = t[l4] & 0x000ffffffffff000ULL;
	}
	t = scratch_map_slot(10, pdpt_phys);
	if ((t[l3] & 1) == 0) {
		pd_phys = new_alloc_table();
		t = scratch_map_slot(10, pdpt_phys);
		t[l3] = pd_phys | 0x3ULL;
	} else {
		pd_phys = t[l3] & 0x000ffffffffff000ULL;
		if (t[l3] & 0x80) {
			/* 2MB page already there: split it */
			u64 old = t[l3] & 0x000fffffffe00000ULL;
			u64 i;
			u64 oldflags = t[l3] & 0xfffULL & ~0x80ULL;
			pt_phys = new_alloc_table();
			for (i = 0; i < 512; i++)
				write_u64_phys(pt_phys, i * 8, (old + i * 0x1000) | oldflags);
			t = scratch_map_slot(10, pdpt_phys);
			t[l3] = pt_phys | 0x3ULL;
			pd_phys = 0;
			goto have_pt;
		}
	}
	t = scratch_map_slot(10, pd_phys);
	if ((t[l2] & 1) == 0) {
		pt_phys = new_alloc_table();
		t = scratch_map_slot(10, pd_phys);
		t[l2] = pt_phys | 0x3ULL;
	} else {
		pt_phys = t[l2] & 0x000ffffffffff000ULL;
	}
have_pt:
	write_u64_phys(pt_phys, l1 * 8, (pa & 0x000ffffffffff000ULL) | flags);
}

static void build_staging_and_stub(struct final_req *req, u64 pml4_phys,
                                   u64 stub_va, u64 *bootinfo_stage_out)
{
	u64 stage_va = STAGING_BASE;
	u64 k_pages = ALIGN_UP(req->kernel_span, 0x1000) >> 12;
	u64 b_pages = ALIGN_UP(req->bootinfo_size, 0x1000) >> 12;
	u64 total_pages, i;
	u64 pdpt_phys = 0, pd_phys = 0, pt_phys = 0;
	u64 cur_l2 = ~0ULL;
	u64 *t;

	*bootinfo_stage_out = STAGING_BASE + (k_pages << 12);

	/* staging PML4 entry 300: one PDPT covers the whole window */
	{
		u64 l4 = (STAGING_BASE >> 39) & 0x1ff;
		pdpt_phys = new_alloc_table();
		write_u64_phys(pml4_phys, l4 * 8, pdpt_phys | 0x3ULL);
		pd_phys = new_alloc_table();
		write_u64_phys(pdpt_phys, 0, pd_phys | 0x3ULL);
	}
	total_pages = k_pages + b_pages;
	for (i = 0; i < total_pages; i++) {
		u64 va = stage_va + (i << 12);
		u64 srcva;
		u64 l2 = (va >> 21) & 0x1ff;
		u64 l1 = (va >> 12) & 0x1ff;
		u64 pa;
		int ok = 0;

		if (i < k_pages)
			srcva = req->kernel_buf + (i << 12);
		else
			srcva = req->bootinfo_buf + ((i - k_pages) << 12);
		pa = old_translate(srcva, &ok);
		if (!ok)
			spin_forever();
		if (l2 != cur_l2) {
			pt_phys = new_alloc_table();
			write_u64_phys(pd_phys, l2 * 8, pt_phys | 0x3ULL);
			cur_l2 = l2;
		}
		write_u64_phys(pt_phys, l1 * 8, (pa & ~0xfffULL) | 0x3ULL);
	}

	/* stub page at stub_va -> phys 0x4000 */
	if (stub_va < 0x40000000ULL) {
		/* split low identity PDE covering stub_va */
		u64 l2 = (stub_va >> 21) & 0x1ff;
		u64 l1 = (stub_va >> 12) & 0x1ff;
		u64 pd0_phys;
		u64 pt = new_alloc_table();
		u64 j;
		(void)t;
		/* PML4[0] -> PDPT; PDPT[0] -> PD0 */
		t = scratch_map_slot(10, pml4_phys);
		{
			u64 e = t[0] & 0x000ffffffffff000ULL;
			t = scratch_map_slot(10, e);
			pd0_phys = t[0] & 0x000ffffffffff000ULL;
		}
		for (j = 0; j < 512; j++) {
			u64 pa = (l2 << 21) + (j << 12);
			u64 fl = 0x3ULL;
			if (j == l1) {
				pa = 0x4000;
			}
			write_u64_phys(pt, j * 8, pa | fl);
		}
		write_u64_phys(pd0_phys, l2 * 8, pt | 0x3ULL);
	} else {
		new_map_page(pml4_phys, stub_va, 0x4000, 0x3ULL);
	}
	(void)pdpt_phys;
	(void)t;
}

static u64 mtrr_range_mask(u64 size, u64 phys_mask)
{
	u64 m = (~(size - 1)) & phys_mask & ~0xfffULL;
	return m | 0x800ULL;
}

static void set_mtrrs(void)
{
	/* PS4 pages live in three 2GB windows: 0..2GB, 6..8GB, 8..10GB. */
	u32 maxphy = cpu_max_phys_bits();
	u64 pmask = (maxphy >= 64) ? ~0ULL : (((u64)1 << maxphy) - 1);
	u64 mask = mtrr_range_mask(0x80000000ULL, pmask); /* 2GB */

	wrmsr64(0x2ff, 0x00000800ULL); /* E=1, FE=0, UC */
	__asm__ volatile("wbinvd");
	wrmsr64(0x200, (0x000000000ULL & pmask) | 6ULL);
	wrmsr64(0x201, mask);
	wrmsr64(0x202, (0x180000000ULL & pmask) | 6ULL);
	wrmsr64(0x203, mask);
	wrmsr64(0x204, (0x200000000ULL & pmask) | 6ULL);
	wrmsr64(0x205, mask);
	if (g_probe.fb_valid) {
		u64 start = g_probe.fb_base;
		u64 end = ALIGN_UP(start + g_probe.fb_bytes, 0x1000);
		u64 size, fb_base = 0;
		int ok = 0;

		for (size = 0x1000; size <= 0x10000000ULL; size <<= 1) {
			u64 aligned = start & ~(size - 1);
			if (aligned + size >= end) {
				fb_base = aligned;
				ok = 1;
				break;
			}
		}
		if (ok && fb_base >= 0x100000ULL) {
			u64 fmask = mtrr_range_mask(size, pmask);
			wrmsr64(0x206, (fb_base & pmask) & ~0xfffULL); /* UC */
			wrmsr64(0x207, fmask);
		}
	}
	wrmsr64(0x2ff, 0x00000800ULL); /* E=1, FE=0, default UC */
	__asm__ volatile("wbinvd");
}

static void send_init_ipi(u64 scratch_slot_phys)
{
	u64 apic_base = rdmsr64(0x1b);
	u64 icr = 0x000c4500ULL; /* INIT, all excluding self, assert */
	if ((apic_base & (1ULL << 10)) && g_probe.x2apic) {
		wrmsr64(0x830, icr);
	} else {
		u64 apic_phys = apic_base & 0x000ffffffffff000ULL;
		u8 *p = (u8 *)scratch_map_slot(5, apic_phys);
		volatile u32 *icr_low = (volatile u32 *)(p + 0x300);
		volatile u32 *icr_high = (volatile u32 *)(p + 0x310);
		int i;
		*icr_high = 0;
		*icr_low = (u32)icr;
		for (i = 0; i < 1000000; i++) {
			if (!(*icr_low & (1U << 12)))
				break;
		}
	}
	(void)scratch_slot_phys;
	for (volatile int i = 0; i < 2000000; i++)
		__asm__ volatile("pause");
}

static long final_cb(u64 td, struct kexec_args_layout *args)
{
	struct final_req *req;
	u64 flags;
	u64 cr3;
	u64 stub_va;
	u64 pml4_phys, pdpt0_phys, pd0_phys;
	u64 bootinfo_stage;
	u64 root_pages, i;
	u64 *pfn_tbl;
	u64 handoff_phys = 0x6000;
	u8 *hp;
	(void)td;

	flags = save_and_set_ac();
	g_in_ring0 = 1;
	__asm__ volatile("cli" : : : "memory");
	req = (struct final_req *)args->arg1;

	/* recursive self-map sanity */
	cr3 = 0;
	__asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
	if (!g_self_idx ||
	    (*(rec_pml4_entry(g_self_idx)) & 0x000ffffffffff000ULL) !=
	    (cr3 & 0x000ffffffffff000ULL))
		spin_forever();

	stub_va = (u64)ps4_stub_page;

	memset(page_used, 0, sizeof(page_used));
	memset(scratch_pdpt, 0, sizeof(scratch_pdpt));
	memset(scratch_pd, 0, sizeof(scratch_pd));
	memset(scratch_pt, 0, sizeof(scratch_pt));
	mark_used_phys(cr3 & 0x000ffffffffff000ULL);
	mark_old_pages();
	alloc_limit = req->high_reserved_end;

	/* choose a free low PML4 index for the scratch window */
	{
		u64 idx;
		int ok = 0;
		int chk;
		for (chk = 1; chk < 256; chk++) {
			if ((*rec_pml4_entry((u64)chk) & 1) == 0) {
				idx = (u64)chk;
				ok = 1;
				break;
			}
		}
		if (!ok)
			spin_forever();
		scratch_base = idx << 39;
	}
	{
		int ok = 0;
		scratch_pdpt_phys = old_translate((u64)scratch_pdpt, &ok);
		if (!ok) spin_forever();
		scratch_pd_phys = old_translate((u64)scratch_pd, &ok);
		if (!ok) spin_forever();
		scratch_pt_phys = old_translate((u64)scratch_pt, &ok);
		if (!ok) spin_forever();
	}
	{
		u64 sidx = scratch_base >> 39;
		*rec_pml4_entry(sidx) = scratch_pdpt_phys | 0x3ULL;
		scratch_pdpt[0] = scratch_pd_phys | 0x3ULL;
		scratch_pd[0] = scratch_pt_phys | 0x3ULL;
		invlpg(scratch_base);
	}

	/*
	 * Stop the other CPUs before overwriting physical pages that Orbis may
	 * still be using. Waiting until after the 450 MB root copy lets other
	 * CPUs run and corrupt the system under us.
	 */
	send_init_ipi(0);

	/* stop the audio stream Orbis left running before taking the display */
	silence_ps4_hda();

	/* take the display early so boot progress stays visible on the TV */
	fb_takeover_and_paint();
	fb_stage_mark(1);

	/* allocate root destination pages and fill the PFN table */
	root_pages = ALIGN_UP(req->root_size, 0x1000) >> 12;
	pfn_tbl = (u64 *)(req->bootinfo_buf + req->pfn_off);
	alloc_cursor = HIGH_BASE;
	for (i = 0; i < root_pages; i++) {
		u64 phys = alloc_page();
		u8 *dst;
		u64 sector0 = i * 8;
		u64 j;
		if (!phys)
			spin_forever();
		dst = (u8 *)scratch_map_slot(1, phys);
		memset(dst, 0, 4096);
		{
			u64 off = i * 4096;
			if (off < req->root_size) {
				u64 n = req->root_size - off;
				if (n > 4096)
					n = 4096;
				memcpy(dst, (const u8 *)req->root_buf + off, n);
			}
		}
		for (j = 0; j < 8; j++) {
			if (sector0 + j < (req->root_size >> 9))
				pfn_tbl[sector0 + j] = phys >> 12;
		}
	}
	fb_stage_mark(2);

	/* build the new page tables */
	pml4_phys = new_alloc_table();
	pdpt0_phys = new_alloc_table();
	pd0_phys = new_alloc_table();
	write_u64_phys(pml4_phys, 0 * 8, pdpt0_phys | 0x3ULL);
	write_u64_phys(pdpt0_phys, 0 * 8, pd0_phys | 0x3ULL);
	for (i = 0; i < 512; i++)
		write_u64_phys(pd0_phys, i * 8, (i << 21) | 0x83ULL);
	build_staging_and_stub(req, pml4_phys, stub_va, &bootinfo_stage);
	if (alloc_cursor > req->high_reserved_end)
		spin_forever();
	fb_stage_mark(3);

	/* copy the stub page to low physical memory */
	{
		u8 *dst = (u8 *)scratch_map_slot(4, 0x4000);
		memcpy(dst, ps4_stub_page, 4096);
	}
	fb_stage_mark(4);

	/* handoff block, GDT and GDTR at 0x6000 */
	hp = (u8 *)scratch_map_slot(0, handoff_phys);
	memset(hp, 0, 4096);
	*(u64 *)(hp + 0x00) = STAGING_BASE;
	*(u64 *)(hp + 0x08) = req->kernel_span;
	*(u64 *)(hp + 0x10) = bootinfo_stage;
	*(u64 *)(hp + 0x18) = req->bootinfo_size;
	*(u64 *)(hp + 0x20) = req->entry_phys;
	*(u64 *)(hp + 0x28) = BI_PHYS_BASE;
	{
		u16 gdtr_limit = 0x1f;
		u64 gdtr_base = 0x6800;
		u64 gdt[4];
		gdt[0] = 0;
		gdt[1] = 0x00cf9a000000ffffULL;
		gdt[2] = 0x00cf92000000ffffULL;
		gdt[3] = 0;
		/* GDTR is a packed 10-byte structure */
		*(u16 *)(hp + 0x7f0) = gdtr_limit;
		*(u64 *)(hp + 0x7f2) = gdtr_base;
		memcpy(hp + 0x800, gdt, sizeof(gdt));
	}
	fb_stage_mark(5);

	/* set cache attrs and switch */
	set_mtrrs();
	fb_stage_mark(6);

	/* no translated DMA in the new kernel: turn Orbis's IOMMU off */
	disable_ps4_iommu();

	/* clear AC and jump to the relocated stub under the new CR3 */
	fb_stage_mark(7);
	clear_ac();
	(void)flags;
	__asm__ volatile("cli" : : : "memory");
	ps4_jump_to_stub(pml4_phys, stub_va);
}

/* ------------------------------------------------------------------ */
/* main                                                               */
/* ------------------------------------------------------------------ */

extern char __bss_start[] __attribute__((visibility("hidden")));
extern char __bss_end[] __attribute__((visibility("hidden")));

static char g_cmdline[256];

static void append_str(char *dst, int *pos, int max, const char *s)
{
	while (*s && *pos < max - 1)
		dst[(*pos)++] = *s++;
	dst[*pos] = 0;
}

static void append_hex(char *dst, int *pos, int max, u64 v)
{
	const char H[] = "0123456789abcdef";
	char tmp[24];
	int n = 0;
	if (!v) {
		append_str(dst, pos, max, "0");
		return;
	}
	while (v && n < 20) {
		tmp[n++] = H[v & 15];
		v >>= 4;
	}
	while (n > 0) {
		char c[2];
		c[0] = tmp[--n];
		c[1] = 0;
		append_str(dst, pos, max, c);
	}
}

int ps4_main(u64 caller_ret)
{
	void *kfile = NULL, *rootimg = NULL;
	u64 kfile_size = 0, root_size = 0;
	u8 *kernel_image = NULL;
	u64 kernel_span = 0, entry_off = 0, kc_hdr_off = 0;
	struct root_info ri;
	u8 *bi = NULL;
	u64 pfn_count, bi_size;
	u64 high_reserved_end, ksize;
	BootArgs *ba;
	EfiSystemTable64 *st;
	u32 dt_len;
	u32 cmdlen;
	int pos;

	/*
	 * Fault in every BSS page from user mode first. A page that is only
	 * demand-mapped and first touched in ring0 takes a page fault in kernel
	 * mode, which is fatal.
	 */
	memset(__bss_start, 0, (u64)(__bss_end - __bss_start));

	resolve_syscalls(caller_ret);
	klog_str("ps4-loader: start\n");

	/* probe hardware through staged ring0 callbacks */
	{
		struct kexec_args_layout ka;
		u64 r;
		int st;
		memset(&g_probe, 0, sizeof(g_probe));
		for (st = 1; st <= 6; st++) {
			ka.fn = (u64)&probe_cb;
			ka.arg1 = (u64)&g_probe;
			ka.arg2 = (u64)st;
			ka.arg3 = ka.arg4 = ka.arg5 = 0;
			r = sys_kexec(ka.fn, ka.arg1, ka.arg2, 0, 0, 0);
			if ((i64)r < 0) {
				klog_hex("ps4-loader: kexec probe error ", r);
				spin_forever();
			}
			klog_dec("ps4-loader: probe ok ", (u64)st);
		}
	}
	klog_hex("ps4-loader: cr3 ", g_probe.cr3);
	klog_hex("ps4-loader: rec ok ", g_probe.rec_ok);
	klog_dec("ps4-loader: self map ", g_probe.self_idx);
	if (!g_self_idx)
		spin_forever();
	klog_hex("ps4-loader: apic id ", g_probe.apic_id);
	klog_hex("ps4-loader: uart base ", g_probe.uart_base);
	klog_hex("ps4-loader: tsc hz ", g_probe.tsc_hz);
	klog_hex("ps4-loader: apic base ", g_probe.apic_base);
	klog_hex("ps4-loader: x2apic ", g_probe.x2apic);
	klog_hex("ps4-loader: maxphy ", g_probe.maxphy);
	klog_hex("ps4-loader: mtrr def ", g_probe.mtrr_def);
	klog_hex("ps4-loader: mtrr cap ", g_probe.mtrr_cap);
	klog_hex("ps4-loader: fb en ", g_probe.fb_raw_en);
	klog_hex("ps4-loader: fb ctl ", g_probe.fb_raw_ctl);
	klog_hex("ps4-loader: fb xe ", g_probe.fb_raw_xe);
	klog_hex("ps4-loader: fb ye ", g_probe.fb_raw_ye);
	klog_hex("ps4-loader: fb pitch ", g_probe.fb_raw_pitch);
	klog_hex("ps4-loader: fb plo ", g_probe.fb_raw_plo);
	klog_hex("ps4-loader: fb phi ", g_probe.fb_raw_phi);
	klog_hex("ps4-loader: fb ilo ", g_probe.fb_raw_ilo);
	klog_hex("ps4-loader: fb ihi ", g_probe.fb_raw_ihi);
	klog_hex("ps4-loader: crtc ctl ", g_probe.crtc_ctl);
	klog_hex("ps4-loader: fb0 en ", g_probe.fb_cand_en[0]);
	klog_hex("ps4-loader: fb0 geom ", g_probe.fb_cand_geom[0]);
	klog_hex("ps4-loader: fb0 addr ", g_probe.fb_cand_addr[0]);
	klog_hex("ps4-loader: fb1 en ", g_probe.fb_cand_en[1]);
	klog_hex("ps4-loader: fb1 geom ", g_probe.fb_cand_geom[1]);
	klog_hex("ps4-loader: fb1 addr ", g_probe.fb_cand_addr[1]);
	klog_hex("ps4-loader: fb2 en ", g_probe.fb_cand_en[2]);
	klog_hex("ps4-loader: fb2 geom ", g_probe.fb_cand_geom[2]);
	klog_hex("ps4-loader: fb2 addr ", g_probe.fb_cand_addr[2]);
	klog_hex("ps4-loader: fb4 en ", g_probe.fb_cand_en[3]);
	klog_hex("ps4-loader: fb4 geom ", g_probe.fb_cand_geom[3]);
	klog_hex("ps4-loader: fb4 addr ", g_probe.fb_cand_addr[3]);
	if (g_probe.fb_valid) {
		klog_hex("ps4-loader: framebuffer ", g_probe.fb_base);
		klog_dec("ps4-loader: width ", g_probe.fb_width);
		klog_dec("ps4-loader: height ", g_probe.fb_height);
		klog_dec("ps4-loader: pitch ", g_probe.fb_pitch);
	} else {
		klog_str("ps4-loader: no active display\n");
	}

	if (read_file_all("/data/puredarwin-ps4-kernel", &kfile, &kfile_size) != 0)
		spin_forever();
	klog_hex("ps4-loader: kernel size ", kfile_size);

	if (macho_prepare((const u8 *)kfile, kfile_size, &kernel_image, &kernel_span,
	                  &entry_off, &kc_hdr_off) != 0) {
		klog_str("ps4-loader: bad kernel Mach-O\n");
		spin_forever();
	}
	klog_hex("ps4-loader: kernel span ", kernel_span);
	klog_hex("ps4-loader: kernel entry ", 0x100000ULL + entry_off);
	kfile = NULL;

	if (file_exists(PS4_USB_ROOT_MARKER)) {
		/* boot the same root image from a USB disk instead of RAM: XNU
		 * finds the GPT partition by its UUID and mounts ext4 read-write,
		 * so /var/log and other changes stay on the disk */
		klog_str("ps4-loader: USB persistent root mode\n");
		memset(&ri, 0, sizeof(ri));
		memcpy(ri.root_uuid, PS4_ROOT_UUID, sizeof(PS4_ROOT_UUID));
		memcpy(ri.ext4_uuid, PS4_ROOT_UUID, sizeof(PS4_ROOT_UUID));
		if (parse_uuid(ri.root_uuid, ri.platform_uuid) != 0) {
			int ui;
			for (ui = 0; ui < 16; ui++)
				ri.platform_uuid[ui] = (u8)(0x40 + ui);
		}
		rootimg = NULL;
		root_size = 0;
	} else {
		if (read_file_all("/data/puredarwin-ps4-root.img", &rootimg, &root_size) != 0)
			spin_forever();
		klog_hex("ps4-loader: root size ", root_size);
		if (parse_root_image((const u8 *)rootimg, root_size, &ri) != 0) {
			klog_str("ps4-loader: bad root image\n");
			spin_forever();
		}
	}
	klog_str("ps4-loader: root uuid ");
	klog_str(ri.root_uuid);
	klog_str("\nps4-loader: ext4 uuid ");
	klog_str(ri.ext4_uuid);
	klog_str("\n");

	/* command line */
	pos = 0;
	append_str(g_cmdline, &pos, sizeof(g_cmdline),
	           "-v debug=0x218 keepsyms=1 serial=3 cpus=1 -noprogress pci=2");
	if (g_probe.uart_base) {
		append_str(g_cmdline, &pos, sizeof(g_cmdline), " mmio_uart=0x");
		append_hex(g_cmdline, &pos, sizeof(g_cmdline), g_probe.uart_base);
	}
	cmdlen = pos;

	pfn_count = root_size >> 9;
	bi_size = ALIGN_UP(BI_PFN_OFF + pfn_count * 8, 0x1000);
	if (bi_size > 0x10000000ULL) {
		klog_str("ps4-loader: root image too large\n");
		spin_forever();
	}
	bi = (u8 *)xmmap(bi_size);
	if (!bi) {
		klog_str("ps4-loader: bootinfo mmap failed\n");
		spin_forever();
	}
	memset(bi, 0, bi_size);

	/* reserve high destination pages in the memory map, with table headroom */
	high_reserved_end = HIGH_BASE + ALIGN_UP(root_size, 0x1000) + 0x10000000ULL;
	if (high_reserved_end > HIGH_LIMIT)
		high_reserved_end = HIGH_LIMIT;

	ba = (BootArgs *)(bi + BI_BOOTARGS_OFF);
	st = (EfiSystemTable64 *)(bi + BI_EFI_OFF);
	{
		EfiMemoryRange *mm = (EfiMemoryRange *)(bi + BI_MMAP_OFF);
		u32 n = 0;
#define ADD_MM(base, len, type, attr) do { \
		mm[n].Type = (type); mm[n].Pad = 0; \
		mm[n].PhysicalStart = (base); mm[n].VirtualStart = 0; \
		mm[n].NumberOfPages = (len) >> 12; mm[n].Attribute = (attr); \
		n++; \
	} while (0)
		ADD_MM(0x0ULL, 0x100000ULL, 0, 0);
		if (g_probe.fb_valid && g_probe.fb_base >= 0x100000ULL &&
		    g_probe.fb_base < 0x80000000ULL) {
			u64 fb_start = g_probe.fb_base;
			u64 fb_end = ALIGN_UP(fb_start + g_probe.fb_bytes, 0x1000);
			if (fb_start > 0x100000ULL)
				ADD_MM(0x100000ULL, fb_start - 0x100000ULL, 7, 8);
			if (fb_end > 0x80000000ULL)
				fb_end = 0x80000000ULL;
			ADD_MM(fb_start, fb_end - fb_start, 0, 0);
			if (fb_end < 0x80000000ULL)
				ADD_MM(fb_end, 0x80000000ULL - fb_end, 7, 8);
		} else {
			ADD_MM(0x100000ULL, 0x7ff00000ULL, 7, 8);
		}
		ADD_MM(0x80000000ULL, 0x80000000ULL, 0, 0);
		ADD_MM(0x100000000ULL, 0x80000000ULL, 0, 0);
		ADD_MM(HIGH_BASE, high_reserved_end - HIGH_BASE, 0, 0);
		ADD_MM(high_reserved_end, HIGH_LIMIT - high_reserved_end, 7, 8);
		ADD_MM(HIGH_LIMIT, 0x280000000ULL - HIGH_LIMIT, 0, 0);
#undef ADD_MM
		ba->MemoryMap = (u32)(BI_PHYS_BASE + BI_MMAP_OFF);
		ba->MemoryMapSize = n * sizeof(EfiMemoryRange);
		ba->MemoryMapDescriptorSize = sizeof(EfiMemoryRange);
		ba->MemoryMapDescriptorVersion = 1;
	}

	/* device tree */
	build_devtree(bi + BI_DT_OFF, BI_DT_MAX, &dt_len, g_cmdline, &g_probe, &ri,
	              root_size, pfn_count);
	if (dt_len == 0 || dt_len > BI_DT_MAX) {
		klog_str("ps4-loader: device tree overflow\n");
		spin_forever();
	}

	/* EFI system table with valid signature and CRC32 */
	memset(st, 0, sizeof(*st));
	st->Hdr.Signature = 0x5453595320494249ULL;
	st->Hdr.Revision = 0x00020000U;
	st->Hdr.HeaderSize = 0x78U;
	st->Hdr.CRC32 = 0;
	st->Hdr.CRC32 = crc32_std(0, (const u8 *)st, 0x78);

	/* boot_args */
	ba->Revision = 1;
	ba->Version = 2;
	ba->efiMode = 64;
	ba->debugMode = 0;
	ba->flags = 0xc0;
	memcpy(ba->CommandLine, g_cmdline, (u64)cmdlen + 1);
	ba->deviceTreeP = (u32)(BI_PHYS_BASE + BI_DT_OFF);
	ba->deviceTreeLength = dt_len;
	ba->kaddr = 0x100000;
	{
		u64 kend = 0x100000ULL + kernel_span;
		u64 bend = BI_PHYS_BASE + bi_size;
		u64 pend = kend > bend ? kend : bend;
		u64 physfree = ALIGN_UP(pend, 0x200000ULL);
		ksize = physfree - 0x100000ULL;
	}
	ba->ksize = (u32)ksize;
	ba->efiSystemTable = (u32)(BI_PHYS_BASE + BI_EFI_OFF);
	ba->kslide = 0;
	ba->PhysicalMemorySize = 0x200000000ULL;
	ba->FSBFrequency = 100000000ULL;
	ba->csrActiveConfig = 0;
	if (g_probe.fb_valid) {
		ba->Video.v_display = 2; /* FB_TEXT_MODE */
		ba->Video.v_rowBytes = g_probe.fb_pitch * 4;
		ba->Video.v_width = g_probe.fb_width;
		ba->Video.v_height = g_probe.fb_height;
		ba->Video.v_depth = 32;
		ba->Video.v_rotate = 0;
		ba->Video.v_baseAddr = g_probe.fb_base | 1ULL;
	}
	if (kc_hdr_off)
		ba->KC_hdrs_vaddr = 0x100000ULL + kc_hdr_off;
	else
		ba->KC_hdrs_vaddr = 0;

	/* final ring0 transition */
	g_final.kernel_buf = (u64)kernel_image;
	g_final.kernel_span = kernel_span;
	g_final.bootinfo_buf = (u64)bi;
	g_final.bootinfo_size = bi_size;
	g_final.entry_phys = 0x100000ULL + entry_off;
	g_final.root_buf = (u64)rootimg;
	g_final.root_size = root_size;
	g_final.pfn_off = BI_PFN_OFF;
	g_final.high_reserved_end = high_reserved_end;
	klog_str("ps4-loader: syncing filesystems\n");
	(void)sys_sync_fn();
	klog_str("ps4-loader: entering ring0 transition\n");
	{
		u64 r;
		r = sys_kexec((u64)&final_cb, (u64)&g_final, 0, 0, 0, 0);
		klog_hex("ps4-loader: kexec final returned ", r);
	}
	spin_forever();
	return 0;
}
