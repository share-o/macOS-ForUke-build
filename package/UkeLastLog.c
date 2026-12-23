// SPDX-License-Identifier: MIT
// Keep a persistent dump of the kernel message buffer in the reserved pram.
//
// The window is the one XNU maps for its embedded panic log (`[payload.adt] panic_region`,
// 0x9FFE00000 for 0x200000 bytes, published as the root `pram` node). This file writes a *log record*
// of its own at +0x1C0000 - see the constants below - and the firmware that boots next prints it as
// UKELOG: lines in its own log file, which is how a kernel log becomes readable without a photograph
// of the panel and without a storage driver inside the kernel.
//
// The low half of the window stays XNU's embedded-panic FUNK record; the ramoops half at +0x200000 is
// a Linux pstore console ring (persistent_ram_buffer, sig 0x43474244) and is inert while the window is
// 2 MiB (its guard below skips it). The same snapshot can also be appended to the userdata log window
// through NativeUfs, which is what makes it readable from recovery; that half needs sheng-log=1 and
// the writer never allocates, changes translation, or touches a device register.
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <sys/appleapiopts.h>
#include <mach/vm_types.h>
#include <kern/debug.h>
#include <kern/misc_protos.h>
#include <kern/sched.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/msgbuf.h>
#include <IOKit/IOLib.h>

extern vm_offset_t gPanicBase;
extern vm_offset_t ml_io_map_wcomb(vm_offset_t, vm_size_t);
extern unsigned int gPanicSize;
extern int desiredvnodes;
extern uint64_t sane_size;
extern void uke_crash_log_start(void);
extern void uke_adv_log_start(void);
extern void pe_print_last_panic_again(void);
#if defined(UKE_SOURCE_STORAGE_LOG)
/* Defined by the BootLogDefaults.c the storage adapter generates when this file is the writer. */
extern volatile uint32_t boot_log_rounds;
#endif

/* The fixed page the boot marks go to (see uke_mark below); also UkePramLog.h's KERNEL stamp. */
#define UKE_MARK_BASE   0x9FFDFD000ull
/* Marks start 0x100 into the page: the firmware stamps bytes 0..0x1F itself every boot. */
#define UKE_MARK_OFFSET 0x100u

#define UKE_LAST_LOG_INTERVAL_MS 500

// The userdata (UFS) half is built only when the configuration asks for it
// (build-boot-log.py passes -DUKE_LOG_USERDATA=1 when CONFIG_XNU_LOG_USERDATA=y). Without it only the
// pram record is written, which is the half the firmware reads back on the next boot.
//
// The storage runtime compiles this same file as the board's log writer
// (build-sheng-source-storage.py: UkeLastLog.c replaces BootLog.c and the unit gets
// -DUKE_SOURCE_STORAGE_LOG=1). In that build native_ufs_log_open/write/sync come from the source UFS
// driver instead of the freestanding transport, so the userdata half is on by construction — that is
// exactly what UKE_LOG_USERDATA gates. Allenwdk/UniXNU-uke's UkeLastLog.c carries no such guard at all
// for the same reason.
#if defined(UKE_SOURCE_STORAGE_LOG) && !defined(UKE_LOG_USERDATA)
#define UKE_LOG_USERDATA 1
#endif
// The source-storage build compiles this file as libShengUfs.a's writer (build-sheng-source-storage.py),
// and that driver owns the controller: the freestanding transport (and its ufs_log_start) is not in that
// link at all, so the start must be a local no-op or the archive stops with an undefined symbol.
#if defined(UKE_SOURCE_STORAGE_LOG) && !defined(UKE_LOG_DRIVER_MANAGED)
#define UKE_LOG_DRIVER_MANAGED 1
#endif
#ifndef UKE_LOG_USERDATA
#define UKE_LOG_USERDATA 0
#endif

// The ramoops console zone: a Linux pstore region at the window's second MiB, which the uke Linux
// ramoops backend exposes at /sys/fs/pstore/console-ramoops-0. Skipped unless the window is >= 4 MiB.
#define UKE_RAMOOPS_OFFSET  0x200000u
#define UKE_RAMOOPS_SIZE    0x200000u
#define UKE_RAMOOPS_MAGIC   0x43474244u /* "DBGC", see Linux pstore_ram.h */

// ---- the log record ------------------------------------------------------------------------
//
// Why this is not the embedded-panic FUNK header any more. Until b150 this writer published the msgbuf
// tail *as* an embedded panic record (eph_magic = FUNK, text after the header, eph_panic_log_len =
// length). Three readers take that header at its word - XNU's own check_for_panic_log /
// pe_print_last_panic, the firmware's ReadPanicAt (UkeBootMemoryDxe.c) and the boot menu's "last
// panic:" line - so a plain log snapshot was indistinguishable from a real panic: the menu showed a
// random kernel log line as the panic, and the firmware's UKEMEM: panic line did the same. The FUNK
// header now belongs to the panic path alone (XNU's PE_init_panicheader / SavePanicInfo and the port's
// uke_stage_last_panic), and the log record has its own magic, in its own area of the same window.
//
// Layout of the record area, at the tail of the 2 MiB window:
//
//   0x9FFE00000 + 0x000000   XNU's panic header (0xE1 bytes) and panic text, growing forward
//   0x9FFE00000 + 0x1C0000   slot 0: 32-byte header + up to 131040 bytes of msgbuf
//   0x9FFE00000 + 0x1E0000   slot 1: the same
//   0x9FFE00000 + 0x200000   end of the window = end of physical DRAM
//
//   arena      = 0x200000 - 0x1C0000 = 0x40000 = 262144 bytes, two slots of 0x20000 = 131072
//   text/slot  = 0x20000 - 32 = 131040 bytes; msgbuf is 128 KiB in a DEVELOPMENT kernel
//                (CONFIG_MSG_BSIZE_DEV, config/MASTER:282), so a full ring fits with 32 bytes spare
//   collision  = a panic text would have to exceed 0x1C0000 - 0xE1 = 1834783 bytes (1.75 MiB) to reach
//                slot 0, and XNU caps it at gPanicSize - 0xE1 = 2096927; the writer also stops for good
//                as soon as the header reads FUNK, so the only way to touch it is a panic that both ran
//                past 1.75 MiB and happened after this writer's last snapshot.
//
// Mirrored, field for field, in the firmware reader
// workspace/uefi-uke/Platforms/Xiaomi/ukePkg/Include/UkePramLog.h (also archived as
// firmware/files/Platforms/Xiaomi/ukePkg/Include/UkePramLog.h); work/analysis/check-log-pram.py
// parses both sources and fails when they drift.
#define UKE_LOG_ARENA_OFFSET   0x1C0000u
#define UKE_LOG_SLOT_BYTES     0x20000u
#define UKE_LOG_SLOTS          2u
#define UKE_LOG_HDR_BYTES      32u
#define UKE_LOG_TEXT_CAPACITY  (UKE_LOG_SLOT_BYTES - UKE_LOG_HDR_BYTES)
#define UKE_LOG_MAGIC          0x474F4C55u /* 'ULOG' */
#define UKE_LOG_COMMIT         0x54494D43u /* 'CMIT' */
#define UKE_LOG_VERSION        1u

struct uke_log_header {
	uint32_t magic;
	uint32_t version;
	uint32_t sequence;
	uint32_t length;
	uint32_t capacity;
	uint32_t commit;
	uint32_t flags;
	uint32_t reserved;
} __attribute__((packed));


// NEVER call memcpy here. The kernel's memcpy copies eight bytes at a time and does not check
// alignment, because on arm64 a misaligned access to Normal memory is normally permitted - but this
// kernel runs with SCTLR_EL1.A set, so it is not. b263 died inside `_memcpy + 0xb4` (`str x6,[x3],#8`)
// with esr 0x96000061 and a FAR ending in 0xb2, called from the Advanced Logger's message copy, whose
// source is a byte offset into msgbuf. A volatile byte loop is the only form the compiler may not widen:
// plain `d[i] = s[i]` is merged back into wide stores, exactly like the packed-struct bug of b256.
static void
uke_byte_copy(void *destination, const void *source, size_t count)
{
	volatile unsigned char *to = (volatile unsigned char *)destination;
	const volatile unsigned char *from = (const volatile unsigned char *)source;
	size_t index;

	for (index = 0; index < count; index++) {
		to[index] = from[index];
	}
}

static uint32_t ukeLogSequence;
static uint64_t ukeLogLastTick;
#if UKE_LOG_USERDATA
// sheng-log=1: the userdata (UFS) half only. It is a boot arg of its own because that transport maps
// the UFS controller and programs its SMMU before any kext runs, which is a separate experiment from
// "keep a log in DRAM" and must stay switchable without touching this writer.
static int ukeShengLog;
#endif

struct uke_ramoops_buffer {
	uint32_t sig;
	uint32_t start;
	uint32_t size;
	uint8_t data[];
};

static uint32_t uke_ramoops_last_write;
static int uke_ramoops_initialized;
/* Set by the panic screen before it stages its text at gPanicBase; the two pram
 * writers below must leave that block alone once it is set. */
static volatile int ukePanicStaged;

static void
uke_ramoops_append(struct uke_ramoops_buffer *buffer, size_t capacity,
    const uint8_t *src, size_t count)
{
	size_t start, size, first;

	if (count == 0) {
		return;
	}
	if (count > capacity) {
		src += count - capacity;
		count = capacity;
	}
	start = buffer->start;
	size = buffer->size;
	if (start >= capacity) {
		start = 0;
	}
	if (size > capacity) {
		size = capacity;
	}
	first = capacity - start;
	if (first > count) {
		first = count;
	}
	uke_byte_copy(buffer->data + start, src, first);
	if (count > first) {
		uke_byte_copy(buffer->data, src + first, count - first);
	}
	size += count;
	if (size > capacity) {
		size = capacity;
	}
	start = (start + count) % capacity;
	// The Linux reader runs after a reset, but publish the bytes before the
	// header so a concurrent reader never sees a size that covers stale data.
	__asm__ volatile("dsb sy" ::: "memory");
	buffer->size = (uint32_t)size;
	buffer->start = (uint32_t)start;
	__asm__ volatile("dsb sy" ::: "memory");
}

static void
uke_ramoops_write(struct msgbuf *m)
{
	struct uke_ramoops_buffer *buffer;
	size_t capacity, size, start, first, tail;
	int write;

	if (gPanicBase == 0 || ukePanicStaged ||
	    gPanicSize < UKE_RAMOOPS_OFFSET + UKE_RAMOOPS_SIZE) {
		return;
	}
	buffer = (struct uke_ramoops_buffer *)(uintptr_t)(gPanicBase + UKE_RAMOOPS_OFFSET);
	capacity = UKE_RAMOOPS_SIZE - sizeof(*buffer);
	write = m->msg_bufx;
	if (write <= 0) {
		return;
	}
	size = (size_t)m->msg_size;
	if (!uke_ramoops_initialized) {
		buffer->sig = UKE_RAMOOPS_MAGIC;
		buffer->start = 0;
		buffer->size = 0;
		__asm__ volatile("dsb sy" ::: "memory");
		uke_ramoops_initialized = 1;
		// Seed the ring with the current msgbuf tail: the display/root work
		// runs before the first 500 ms tick, so a delta-only start would lose
		// the interesting beginning of the boot.
		tail = capacity;
		if (tail > size) {
			tail = size;
		}
		if (tail > (size_t)write) {
			tail = (size_t)write;
		}
		start = ((size_t)write + size - tail) % size;
		first = size - start;
		if (first > tail) {
			first = tail;
		}
		uke_ramoops_append(buffer, capacity,
		    (const uint8_t *)m->msg_bufc + start, first);
		if (tail > first) {
			uke_ramoops_append(buffer, capacity, (const uint8_t *)m->msg_bufc,
			    tail - first);
		}
		uke_ramoops_last_write = (uint32_t)write;
		return;
	}
	if ((uint32_t)write == uke_ramoops_last_write) {
		return;
	}
	if ((uint32_t)write > uke_ramoops_last_write) {
		uke_ramoops_append(buffer, capacity,
		    (const uint8_t *)m->msg_bufc + uke_ramoops_last_write,
		    (size_t)write - uke_ramoops_last_write);
	} else {
		uke_ramoops_append(buffer, capacity,
		    (const uint8_t *)m->msg_bufc + uke_ramoops_last_write,
		    size - uke_ramoops_last_write);
		uke_ramoops_append(buffer, capacity, (const uint8_t *)m->msg_bufc,
		    (size_t)write);
	}
	uke_ramoops_last_write = (uint32_t)write;
}

// Copy the newest bytes of msgbuf into the log record's next slot. Plain stores into the
// write-combining mapping XNU already made for this window, plus a barrier; no allocation, no lock, and
// nothing that can sleep, so this is safe from a thread call, from a probe and from a lock path.
static void
uke_log_record_write(void)
{
	struct uke_log_header *hdr;
	struct msgbuf *m = msgbufp;
	uintptr_t slot;
	char *text;
	size_t size, cap, start, first;
	int write;
	uint32_t sequence;

	if (gPanicBase == 0 || ukePanicStaged) {
		return;
	}
	if ((uint64_t)gPanicSize <
	    (uint64_t)UKE_LOG_ARENA_OFFSET + UKE_LOG_SLOTS * UKE_LOG_SLOT_BYTES) {
		return;
	}
	// Once the header reads FUNK the window belongs to the panic, and a snapshot here would be a log
	// line written over a panic record. See the arena arithmetic above for the only case where the two
	// can meet at all; the panic wins.
	if (*(volatile uint32_t *)(uintptr_t)gPanicBase == (uint32_t)EMBEDDED_PANIC_MAGIC) {
		return;
	}
	if (m == NULL || m->msg_bufc == NULL || m->msg_size <= 1 || m->msg_magic != MSG_MAGIC) {
		return;
	}
	write = m->msg_bufx;
	if (write <= 0) {
		return;
	}

	size = (size_t)m->msg_size;
	cap = UKE_LOG_TEXT_CAPACITY;
	if (cap > size) {
		cap = size;
	}
	sequence = ukeLogSequence + 1u;
	slot = (uintptr_t)gPanicBase + UKE_LOG_ARENA_OFFSET +
	    (uintptr_t)(sequence % UKE_LOG_SLOTS) * UKE_LOG_SLOT_BYTES;
	hdr = (struct uke_log_header *)slot;
	text = (char *)(slot + UKE_LOG_HDR_BYTES);

	// Publish order: clear Commit first, copy the text, fill the header, set Commit last. A reset
	// anywhere in between leaves this slot rejected by the firmware reader and the other slot holding
	// the previous snapshot, which is why the slot alternates.
	hdr->commit = 0;
	__asm__ volatile("dsb sy" ::: "memory");

	// msg_bufr only advances when a reader drains the log, so it may point at stale bytes after the
	// ring wraps. The newest cap bytes before msg_bufx are the ones a reset needs.
	start = ((size_t)write + size - cap) % size;
	first = size - start;
	if (first > cap) {
		first = cap;
	}
	uke_byte_copy(text, m->msg_bufc + start, first);
	if (cap > first) {
		uke_byte_copy(text + first, m->msg_bufc, cap - first);
	}
	__asm__ volatile("dsb sy" ::: "memory");

	hdr->magic = UKE_LOG_MAGIC;
	hdr->version = UKE_LOG_VERSION;
	hdr->sequence = sequence;
	hdr->length = (uint32_t)cap;
	hdr->capacity = (uint32_t)UKE_LOG_TEXT_CAPACITY;
	hdr->flags = 0;
	hdr->reserved = 0;
	__asm__ volatile("dsb sy" ::: "memory");
	hdr->commit = UKE_LOG_COMMIT;
	__asm__ volatile("dsb sy" ::: "memory");

	ukeLogSequence = sequence;
}

// Entry point for call sites outside this file. `why` names the caller in a future record version and is
// not stored yet; it exists so a reader of the call site does not have to guess what it is for.
//
// Rate limited to one snapshot per second, because the callers are independent of each other (the
// heartbeat thread call every 2 s, the writer thread below every 500 ms, and any probe added later) and
// each snapshot is up to 128 KiB through a write-combining mapping.
void
uke_log_snapshot(const char *why)
{
	uint64_t now, frequency;

	(void)why;
	__asm__ volatile("mrs %0, cntvct_el0" : "=r"(now));
	if (ukeLogLastTick != 0) {
		__asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
		if (frequency == 0) {
			frequency = 24000000u;   // the platform's reference clock; backstop for a bad CNTFRQ
		}
		if ((now - ukeLogLastTick) < frequency) {
			return;
		}
	}
	ukeLogLastTick = now;
	uke_log_record_write();
}

// The writer thread's tick: one snapshot, plus the ramoops half when the window is large enough.
static void
uke_last_log_write(void)
{
	if (gPanicBase != 0 && !ukePanicStaged) {
		uke_ramoops_write(msgbufp);
	}
	uke_log_snapshot("thread");
}

// ---- userdata copy --------------------------------------------------------------------------
//
// The pram ring above survives only until the next reset and cannot be read
// from outside the device. The same snapshot is therefore also appended to the
// log window NativeUfs keeps at the end of userdata, which a recovery image or
// a host can read directly with dd.
//
// Layout: the window is a ring of 16 KiB records. Each record is
//
//   [ 0] magic "UKELLOG1"
//   [ 8] sequence number (u64, monotonic)
//   [16] payload length (u32)
//   [20] payload crc32 (u32)
//   [24] reserved
//   [32] payload (the newest bytes of the kernel message buffer)
//
// A reader sorts by sequence and concatenates the contiguous run it finds.
//
// The userdata window needs NativeUfs (`CONFIG_XNU_NATIVE_UFS`), which the macOS
// prelink configuration turns off. Defining UKE_LOG_USERDATA=1 in a configuration
// that links it brings the second copy back; without it only the pram half is
// built, which is the half the UEFI side reads back over USB.
//
#define UKE_UFS_RECORD_BYTES   (16 * 1024)
#define UKE_UFS_RECORD_BLOCKS  (UKE_UFS_RECORD_BYTES / 4096)
#define UKE_UFS_PAYLOAD_BYTES  (UKE_UFS_RECORD_BYTES - 32)
#define UKE_UFS_INTERVAL_MS    2000

#if UKE_LOG_USERDATA
int native_ufs_log_open(uint64_t *firstLba, uint64_t *blocks, const char **why);
int native_ufs_log_write(uint64_t rel, uint32_t blocks, const void *src);
int native_ufs_log_sync(void);
// package/UfsLogKernel.c: maps the host controller and apps-SMMU windows, allocates the transport
// buffer and lock, stops the firmware's request list, programs the UFS stream's SMMU context and
// proves the result with a NOP OUT. Three symbols above then serve the window it attached to.
//
// Called once, not on every tick: it rewrites SMMU routing and stops the boot chain's request list,
// so an unbounded retry would keep re-entering that sequence. UKE_UFS_START_ATTEMPTS spaced ticks is
// enough to ride out an early failure and still stop for good afterwards.
#define UKE_UFS_START_ATTEMPTS 5
#if defined(UKE_LOG_DRIVER_MANAGED)
// The source-storage driver owns the controller and exports native_ufs_log_* itself; there is no second
// transport to attach (and starting one would stop the driver's request list).
int ufs_log_start(const char **why) { if (why) *why = ""; return 1; }
int native_ufs_log_panic(void);
#else
// The freestanding transport (package/UfsLogKernel.c) defines it. Weak, so a kernel without that archive
// still links; arm64e turns the reference into an authenticated $auth_ptr, which is why this branch is
// only used by configurations that force-load the archive.
int ufs_log_start(const char **why) __attribute__((weak_import));
#endif
// The pram beacon slot (+0x1100) is what the firmware's menu prints on the NEXT boot when it finds no
// panic text, so it is the one channel that says whether the userdata writer got anywhere without a
// working USB console, a readable window, or a surviving msgbuf. Declared here because its definition
// is below this half of the file, and a helper used above its definition is what broke b106.
static void uke_last_log_beacon(const char *text);
#endif

#if UKE_LOG_USERDATA
static uint32_t
uke_crc32(const uint8_t *data, size_t length)
{
	uint32_t crc = 0xffffffffU;
	for (size_t i = 0; i < length; i++) {
		crc ^= data[i];
		for (unsigned bit = 0; bit < 8; bit++) {
			crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));
		}
	}
	return ~crc;
}

static uint8_t ukeUfsBuffer[UKE_UFS_RECORD_BYTES] __attribute__((aligned(4096)));
#if defined(UKE_LOG_DRIVER_MANAGED)
static uint8_t ukeUfsPanicBuffer[UKE_UFS_RECORD_BYTES] __attribute__((aligned(4096)));
#endif
static bool ukeUfsStarted;
static unsigned ukeUfsStartAttempts;
static bool ukeUfsOpen;
static bool ukeUfsRefused;
static unsigned ukeUfsRetryRounds;
static uint64_t ukeUfsBlocks;
static uint64_t ukeUfsSeq;
static uint64_t ukeUfsCursor;
#endif /* UKE_LOG_USERDATA */

#if UKE_LOG_USERDATA
// One record: the newest UKE_UFS_PAYLOAD_BYTES of the message buffer.
static size_t
uke_snapshot(uint8_t *out, size_t capacity)
{
	struct msgbuf *m = msgbufp;
	if (m == NULL || m->msg_bufc == NULL || m->msg_size <= 1 || m->msg_magic != MSG_MAGIC) {
		return 0;
	}
	const int write = m->msg_bufx;
	if (write <= 0) {
		return 0;
	}
	size_t size = (size_t)m->msg_size;
	size_t cap = capacity;
	if (cap > size) {
		cap = size;
	}
	size_t start = ((size_t)write + size - cap) % size;
	size_t first = size - start;
	if (first > cap) {
		first = cap;
	}
	uke_byte_copy(out, m->msg_bufc + start, first);
	if (cap > first) {
		uke_byte_copy(out + first, m->msg_bufc, cap - first);
	}
	return cap;
}

static void
uke_ufs_publish(void)
{
	if (ukeUfsRefused) {
		return;
	}
	// Before the window: the transport that serves it. UfsLogKernel.c owns everything the kernel has
	// to do itself -- map 0x01d84000+0x3000 and the apps SMMU, allocate the contiguous request list,
	// stop the firmware's list, program stream 0x60 and send one NOP OUT. It is idempotent once it
	// succeeds, and it is what makes native_ufs_log_* exist at all without CONFIG_XNU_NATIVE_UFS.
	if (!ukeUfsStarted) {
		const char *why = "";
#if defined(UKE_LOG_DRIVER_MANAGED)
		if (!ufs_log_start(&why)) {
#else
		if (ufs_log_start && !ufs_log_start(&why)) {
#endif
			if (++ukeUfsStartAttempts < UKE_UFS_START_ATTEMPTS) {
				return;
			}
			/* Keep retrying: one line per round of attempts, so the reason stays on a console
			 * screen instead of scrolling off once at the second second of the boot. */
			IOLog("UkeLastLog: userdata log transport unavailable: %s\n",
			    why != NULL && why[0] != '\0' ? why : "(no reason)");
			uke_last_log_beacon("UKELOG-NOTRANSPORT");
			ukeUfsStartAttempts = 0;
			if (++ukeUfsRetryRounds > 30) {
				ukeUfsRefused = true;
			}
			return;
		}
		ukeUfsStarted = true;
		IOLog("UkeLastLog: userdata log transport attached\n");
		uke_last_log_beacon("UKELOG-TRANSPORT-OK");
	}
	if (!ukeUfsOpen) {
		const char *why = "";
		uint64_t first = 0, blocks = 0;
		if (!native_ufs_log_open(&first, &blocks, &why)) {
			// "off" and "no root layout" are the normal states before ShengUfs
			// finishes mounting the root layout; keep retrying until it is ready.
			if (why != NULL && strcmp(why, "off") != 0 &&
			    strcmp(why, "no root layout") != 0) {
				IOLog("UkeLastLog: userdata log window unavailable: %s\n",
				    why[0] != '\0' ? why : "(no reason)");
				uke_last_log_beacon("UKELOG-NOWINDOW");
				ukeUfsRefused = true;
			}
			return;
		}
		ukeUfsBlocks = blocks;
		ukeUfsCursor = 0;
		ukeUfsSeq = 0;
		ukeUfsOpen = true;
		IOLog("UkeLastLog: userdata log window at lba %llu, %llu blocks\n",
		    (unsigned long long)first, (unsigned long long)blocks);
		// Distinguishable from TRANSPORT-OK on the menu even when the window then never fills.
		uke_last_log_beacon("UKELOG-WINDOW-OPEN");
	}

	bzero(ukeUfsBuffer, sizeof(ukeUfsBuffer));
	const size_t length = uke_snapshot(ukeUfsBuffer + 32, UKE_UFS_PAYLOAD_BYTES);
	if (length == 0) {
		return;
	}
	memcpy(ukeUfsBuffer, "UKELLOG1", 8);
	uint64_t *seq = (uint64_t *)(ukeUfsBuffer + 8);
	*seq = ukeUfsSeq;                       // little-endian AArch64
	uint32_t *len = (uint32_t *)(ukeUfsBuffer + 16);
	*len = (uint32_t)length;
	uint32_t *crc = (uint32_t *)(ukeUfsBuffer + 20);
	*crc = uke_crc32(ukeUfsBuffer + 32, length);
	__asm__ volatile("dsb sy" ::: "memory");

	if (!native_ufs_log_write(ukeUfsCursor, UKE_UFS_RECORD_BLOCKS, ukeUfsBuffer)) {
		IOLog("UkeLastLog: userdata log write failed at record %llu\n",
		    (unsigned long long)ukeUfsSeq);
		return;
	}
	(void)native_ufs_log_sync();
	ukeUfsSeq++;
#if defined(UKE_SOURCE_STORAGE_LOG)
	/* The source storage runtime's BootLogDefaults.c owns this counter when this file is the writer
	 * (build-sheng-source-storage.py compiles UkeLastLog.c with -DUKE_SOURCE_STORAGE_LOG and drops
	 * BootLog.c, because uke's writer is this one). bsd_init and the board page read it as "a record
	 * has reached the medium", so it counts successful writes only. Allenwdk/UniXNU-uke's own
	 * UkeLastLog.c carries the same increment for the same reason. */
	boot_log_rounds++;
#endif
	ukeUfsCursor = (ukeUfsCursor + UKE_UFS_RECORD_BLOCKS) % ukeUfsBlocks;
	ukeUfsCursor -= ukeUfsCursor % UKE_UFS_RECORD_BLOCKS;
}
#endif /* UKE_LOG_USERDATA */

/* Panic-time staging in the pram: [magic][length][text]. It is only a hand-off:
 * the next boot's writer copies the text into the userdata log window (disk). */
#define UKE_PANIC_SAVE_MAGIC 0x31564153u
static char ukePanicText[1024];
static boolean_t ukePanicTextValid = FALSE;

/* The writers run on other CPUs while the panic screen is parked; let a
 * snapshot that started before the staging flag retire before overwriting
 * the block it is about to keep. */
static void
uke_panic_settle(void)
{
	uint64_t start, now;
	__asm__ volatile("mrs %0, cntvct_el0" : "=r" (start));
	do {
		__asm__ volatile("mrs %0, cntvct_el0" : "=r" (now));
	} while (now - start < 1000000);
}


/*
 * Panic text for the NEXT boot, delivered through the firmware's own pram printer.
 *
 * UkeUsbLogDxe scans five 64-byte slots at pram + 0x37F100 (stride 0x10) and prints each one as quoted
 * text when its first bytes are printable (Drivers/UkeUsbLogDxe/UkeUsbLogDxe.c:1275-1305, 48 characters
 * per slot). That log is exported from the menu as QR codes, so a panic message written there is readable
 * after the next boot without a serial port, a disk driver or a working display path.
 *
 * This is deliberately NOT the /chosen/pram route: board.toml keeps panic_region off because enabling it
 * kills this tree's kernel before the console appears (b156 vs b158, again at b175). We map the region
 * ourselves once, exactly like uke_mark maps its page, and only store bytes: no allocation, no lock, no
 * formatting library, nothing that can fail inside a panic.
 *
 * The reference macOS port solves the same problem by drawing a panic QR (macOS-ForSheng docs/panic-qr.md,
 * up to 4095 bytes with no allocation or lock wait); this is the same idea through the channel this
 * firmware already has.
 */
#define UKE_PRAM_BASE           0xFF800000ULL
#define UKE_PRAM_BYTES          0x380000U
#define UKE_PRAM_PANIC_OFFSET   0x37F100U        /* the first of the five slots the firmware prints */
#define UKE_PRAM_PANIC_SLOT     64U              /* bytes between slots */
#define UKE_PRAM_PANIC_SLOTS    5U
#define UKE_PRAM_PANIC_CHARS    48U              /* what LogPramSlot prints per slot */

static volatile char *gPramPanic;                /* pram + UKE_PRAM_PANIC_OFFSET, mapped once */

static void
uke_panic_publish(const char *message)
{
	static const char tag[] = "UKEP:";
	const size_t tagLen = sizeof(tag) - 1;
	size_t length = 0;
	unsigned slot;

	if (gPramPanic == NULL) {
		return;                                   /* never mapped: nothing to write into */
	}
	const size_t maxMsg = UKE_PRAM_PANIC_SLOTS * UKE_PRAM_PANIC_CHARS - tagLen;
	while ((message[length] != '\0') && (length < maxMsg)) {
		length++;
	}
	for (slot = 0; slot < UKE_PRAM_PANIC_SLOTS; slot++) {
		unsigned index;
		for (index = 0; index < UKE_PRAM_PANIC_CHARS; index++) {
			size_t at = slot * UKE_PRAM_PANIC_CHARS + index;
			char c;
			if (at < tagLen) {
				c = tag[at];
			} else if (at - tagLen < length) {
				c = message[at - tagLen];
			} else {
				c = ' ';
			}
			/* The printer stops at the first byte outside [0x20,0x7f), so a newline would end the
			 * slot: normalise everything into that range. */
			if ((c < 0x20) || (c >= 0x7f)) {
				c = ' ';
			}
			gPramPanic[slot * UKE_PRAM_PANIC_SLOT + index] = c;
		}
	}
	__asm__ volatile("dsb sy" ::: "memory");
}

/* Called once from the log start path: after this the panic hook needs no allocation. */
static void
uke_panic_publish_arm(void)
{
	vm_offset_t va;

	if (gPramPanic != NULL) {
		return;
	}
	va = ml_io_map((vm_offset_t)UKE_PRAM_BASE, (vm_size_t)UKE_PRAM_BYTES);
	if (va == 0) {
		IOLog("UkeLastLog: pram not mappable, panic text will not reach the next boot\n");
		return;
	}
	gPramPanic = (volatile char *)(uintptr_t)(va + UKE_PRAM_PANIC_OFFSET);
	if (gPramPanic[0] == 'U' && gPramPanic[1] == 'K' && gPramPanic[2] == 'E' &&
	    gPramPanic[3] == 'P' && gPramPanic[4] == ':') {
		char prev[UKE_PRAM_PANIC_SLOTS * UKE_PRAM_PANIC_CHARS + 1];
		size_t out = 0;
		for (unsigned slot = 0; slot < UKE_PRAM_PANIC_SLOTS; slot++) {
			for (unsigned index = 0; index < UKE_PRAM_PANIC_CHARS; index++) {
				char c = gPramPanic[slot * UKE_PRAM_PANIC_SLOT + index];
				if (c < 0x20 || c >= 0x7f) c = ' ';
				prev[out++] = c;
			}
		}
		while (out > 0 && prev[out - 1] == ' ') out--;
		prev[out] = '\0';
		IOLog("UKE LAST PRAM PANIC: %s\n", prev);
		for (unsigned i = 0; i < 5; i++) gPramPanic[i] = 0;
		__asm__ volatile("dsb sy" ::: "memory");
	}
	IOLog("UkeLastLog: panic text slot armed at pram+0x%x (prev=%02x%02x%02x%02x)\n",
	      UKE_PRAM_PANIC_OFFSET, (unsigned)(uint8_t)gPramPanic[0], (unsigned)(uint8_t)gPramPanic[1],
	      (unsigned)(uint8_t)gPramPanic[2], (unsigned)(uint8_t)gPramPanic[3]);
}

void
uke_panic_flush(const char *message)
{
	static volatile int flushing;
	static volatile int published;
	const char prefix[] = "UKE PANIC: ";
	size_t used = sizeof(prefix) - 1;

	if (message == NULL) {
		return;
	}
	/* FIRST, and before every guard: the pram slot path needs neither gPanicBase nor gPanicSize, and both
	 * of those are zero on a board whose panic_region is off - which is this one. The first version of this
	 * had the publish call after the guard, so it never ran and the next firmware boot printed
	 * "pram slot 0x37F100: \"P@D\"" instead of the panic text (log/uke-20190100-000141.log). The first
	 * panic wins; a recursive one must not overwrite the record that matters. */
	if (!published) {
		published = 1;
		uke_panic_publish(message);
#if UKE_LOG_USERDATA && defined(UKE_LOG_DRIVER_MANAGED)
		if (ukeShengLog && ukeUfsOpen && ukeUfsBlocks >= UKE_UFS_RECORD_BLOCKS && native_ufs_log_panic()) {
			static const char banner[] = "\n=== UKE PANIC ===\n";
			const size_t bannerLen = sizeof(banner) - 1;
			size_t msgLen = 0;
			while (message[msgLen] != '\0' && msgLen < 768) {
				msgLen++;
			}
			const size_t tailReserve = bannerLen + msgLen + 1;
			const size_t snapCap = UKE_UFS_PAYLOAD_BYTES > tailReserve ? UKE_UFS_PAYLOAD_BYTES - tailReserve : 0;
			size_t usedBytes = 0;
			for (size_t i = 0; i < UKE_UFS_RECORD_BYTES; i++) {
				ukeUfsPanicBuffer[i] = 0;
			}
			if (snapCap > 0) {
				usedBytes = uke_snapshot(ukeUfsPanicBuffer + 32, snapCap);
			}
			uke_byte_copy(ukeUfsPanicBuffer + 32 + usedBytes, banner, bannerLen);
			usedBytes += bannerLen;
			uke_byte_copy(ukeUfsPanicBuffer + 32 + usedBytes, message, msgLen);
			usedBytes += msgLen;
			ukeUfsPanicBuffer[32 + usedBytes] = '\n';
			usedBytes += 1;
			uke_byte_copy(ukeUfsPanicBuffer, "UKELLOG1", 8);
			*(uint64_t *)(ukeUfsPanicBuffer + 8) = ukeUfsSeq + 1;
			*(uint32_t *)(ukeUfsPanicBuffer + 16) = (uint32_t)usedBytes;
			*(uint32_t *)(ukeUfsPanicBuffer + 20) = uke_crc32(ukeUfsPanicBuffer + 32, usedBytes);
			__asm__ volatile("dsb sy" ::: "memory");
			uint64_t cursor = (ukeUfsCursor + UKE_UFS_RECORD_BLOCKS) % ukeUfsBlocks;
			cursor -= cursor % UKE_UFS_RECORD_BLOCKS;
			(void)native_ufs_log_write(cursor, UKE_UFS_RECORD_BLOCKS, ukeUfsPanicBuffer);
			(void)native_ufs_log_sync();
		}
#endif
	}
	if (flushing || gPanicBase == 0 || gPanicSize < 8 + used) {
		return;
	}
	flushing = 1;
	ukePanicStaged = 1;
	__asm__ volatile("dsb sy" ::: "memory");
	uke_panic_settle();
	const size_t capacity = (size_t)gPanicSize - 8;
	size_t length = strlen(message);
	if (length > capacity - used) {
		length = capacity - used;
	}
	uint32_t *header = (uint32_t *)(uintptr_t)gPanicBase;
	uke_byte_copy((char *)(header + 2), prefix, used);
	uke_byte_copy((char *)(header + 2) + used, message, length);
	header[1] = (uint32_t)(used + length);
	__asm__ volatile("dsb sy" ::: "memory");
	header[0] = UKE_PANIC_SAVE_MAGIC;
	__asm__ volatile("dsb sy" ::: "memory");
	flushing = 0;
}

static void
uke_panic_restore(void)
{
	if (gPanicBase == 0 || gPanicSize < 8) {
		return;
	}
	uint32_t *header = (uint32_t *)(uintptr_t)gPanicBase;
	if (header[0] != UKE_PANIC_SAVE_MAGIC) {
		return;
	}
	const uint32_t length = header[1];
	if (length == 0 || (uint64_t)length > (uint64_t)gPanicSize - 8) {
		header[0] = 0;
		return;
	}
	const size_t copy = length < sizeof(ukePanicText) - 1 ? length : sizeof(ukePanicText) - 1;
	memcpy(ukePanicText, (const char *)(header + 2), copy);
	ukePanicText[copy] = '\0';
	ukePanicTextValid = TRUE;
	header[0] = 0;
	__asm__ volatile("dsb sy" ::: "memory");
}

static void
uke_last_log_writer(void *arg, wait_result_t result)
{
	(void)arg;
	(void)result;

	uke_panic_restore();
	if (ukePanicTextValid) {
		IOLog("%s\n", ukePanicText);
		ukePanicTextValid = FALSE;
	}

	unsigned tick = 0;
	for (;;) {
		// The first seconds of msgbuf are flooded by boot logs; report the
		// vnode sizing once the window is long past the ring's early noise.
		if (tick == 240) {
			IOLog("UkeLastLog: vnodes desired=%d sane=%llu\n",
			    desiredvnodes, (unsigned long long)sane_size);
		}
		if (tick == 4) {
			/* Now that kprintf output reaches msgbuf, repeat the previous
			 * boot's panic text so it lands in the userdata window. */
			pe_print_last_panic_again();
		}
		uke_last_log_write();
		// The userdata copy is paced separately: the 32 MiB window only holds
		// 2048 records, so at the pram writer's 500 ms rate it would wrap every
		// seventeen minutes and discard the start of the boot, which is what
		// this copy exists to keep. Two seconds stretches the ring to about an
		// hour.
#if UKE_LOG_USERDATA
		if (ukeShengLog && ((tick % (UKE_UFS_INTERVAL_MS / UKE_LAST_LOG_INTERVAL_MS)) == 0)) {
			uke_ufs_publish();
		}
#endif
		tick++;
		IOSleep(UKE_LAST_LOG_INTERVAL_MS);
	}
}

/* A pram beacon of its own: this STARTUP and the USB one are the two places whose threads have
 * never produced observable output, so each says whether it ran at all in a slot the firmware's
 * printable-run scan can read on the next boot.
 *
 * The window is gPanicBase when XNU found it, and only then the legacy 0xFF800000. The comment here
 * used to claim 0xFF800000 is "the /pram window the ADT declares"; it has not been since the ADT moved
 * the node to the root with [payload.adt] panic_region = 0x9FFE00000, so every beacon this port has
 * ever written went into LLCC hardware space, which is exactly the junk the firmware kept reporting as
 * `pram first text: <garbage>`. Fixing the address is what makes an early-boot beacon readable. */
static void
uke_last_log_beacon(const char *text)
{
	static vm_offset_t va;
	vm_offset_t base;
	unsigned i;

	/*
	 * gPanicBase is re-read on every call rather than cached: the early callers (the GIC arming code, the
	 * USB worker) can run before or after pe_init's check_for_panic_log(), and a cached fallback would
	 * pin every later beacon to the wrong window. Only the legacy mapping is cached, because making it is
	 * the expensive part.
	 */
	base = gPanicBase != 0 ? gPanicBase : va;
	if (base == 0) {
		va = ml_io_map_wcomb(0xFF800000ull, 0x2000);
		base = va;
		if (base == 0) {
			return;
		}
	}
	/* Byte-wise volatile: a vectorised tail store would fault on the legacy device window above. */
	{
		volatile unsigned char *p = (volatile unsigned char *)(base + 0x1100);
		unsigned ended = 0;

		for (i = 0; i < 64; i++) {
			unsigned char ch = 0;
			if (!ended && i < 63) {
				ch = (unsigned char)text[i];
				if (ch == '\0') {
					ended = 1;
				}
			}
			p[i] = ch;
		}
	}
	__asm__ volatile ("dsb sy" ::: "memory");
}

/*
 * Boot marks: one 32-byte slot per stage, at a fixed physical page the firmware reads on the next boot.
 *
 * The point is a ladder, not a message. Every previous round ended with "the window came back empty",
 * which cannot distinguish "the kernel died before writing" from "the write landed somewhere the reader
 * does not look" - and the pram window is currently the wrong place to answer that, because its address
 * is itself under test. This page is separate: the firmware stamps it every boot (UKEMARK2), so the
 * reader can tell our first mark (slot 0) from a dead channel by whether slot 0 is there at all, and
 * each later stage takes its own slot so a boot that dies in Image4 leaves GIC and CONSOLE marks behind.
 *
 * Slot layout (0x40 bytes each, zero padded, at UKE_MARK_BASE + UKE_MARK_OFFSET):
 *   0 arm_init entered      1 console created      2 IOKit lockdown
 *   3 bsd_autoconf entered  4 bsd_autoconf returned  5 a CPU came online
 *   6 GIC armed (uke-gic)   7 spare
 *
 * Writing is a plain store into an ml_io_map()ed page: no locks, no console, safe from any context,
 * including before the scheduler exists and from a secondary CPU.  The stores must stay byte-wide and
 * volatile, exactly like uke_last_log_beacon above: ml_io_map() is Device memory, where an unaligned
 * 32-bit store is an alignment fault, and -O2 happily turns `while (i < 32) at[i++] = 0;` into a
 * `str wzr, [x8, x9]` at the text's (arbitrary) length.  That is not hypothetical: the 26-character
 * "ADV:NONE 00000000 00000000" mark (UkeAdvLogger's slot 7) panicked the kernel at uke_mark+0xa8 with
 * ESR 0x96000061 and FAR = mark base + 0x2da, i.e. the first zero-fill word at offset 26 in slot 7.
 */
void
uke_mark(unsigned int slot, const char *text)
{
	static vm_offset_t base;
	volatile unsigned char *at;
	unsigned i = 0;

	if (slot >= 8) {
		return;
	}
	if (base == 0) {
		base = ml_io_map(UKE_MARK_BASE, 0x1000);
		if (base == 0) {
			return;
		}
	}
	at = (volatile unsigned char *)(base + UKE_MARK_OFFSET + (vm_offset_t)slot * 0x40);
	while ((i < 31) && (text[i] != '\0')) {
		at[i] = (unsigned char)text[i];
		i++;
	}
	while (i < 32) {
		at[i++] = 0;
	}
	__asm__ volatile ("dsb sy" ::: "memory");
}

/*
 * External, for the GIC arming code in pexpert/arm/pe_init.c. That runs before the console exists, so
 * its printf output is lost exactly when it matters; a beacon lands in pram and the firmware prints it
 * on the next boot as `UKEMEM: last log from window ...`. Three hex fields, no formatting library.
 */
void
uke_stage_beacon(uint32_t tag, uint32_t first, uint32_t second)
{
	char text[40];
	const char hex[] = "0123456789abcdef";
	unsigned at = 0;
	int shift;

	text[at++] = 'U'; text[at++] = 'K'; text[at++] = 'E'; text[at++] = 'G'; text[at++] = 'I';
	text[at++] = 'C'; text[at++] = '-' ; text[at++] = '0' + (char)(tag % 10u); text[at++] = ' ';
	for (shift = 28; shift >= 0; shift -= 4) {
		text[at++] = hex[(first >> shift) & 0xfu];
	}
	text[at++] = ' ';
	for (shift = 28; shift >= 0; shift -= 4) {
		text[at++] = hex[(second >> shift) & 0xfu];
	}
	text[at] = 0;
	uke_last_log_beacon(text);
}

/* Defined below, but called by the external entry above it: without this prototype the call is an
 * implicit declaration error, which is exactly how the last round's archive build failed. */
static void uke_last_log_start(void);

/* External entry, for the csr_check and bsd_init hooks: the STARTUP registration alone has never
 * produced observable output in this kernel. */
void
uke_last_log_hook_entry(const char *who)
{
	uke_last_log_beacon(who);
	uke_last_log_start();
}

static void
uke_last_log_start(void)
{
	static int started;
	thread_t thread;

	uke_panic_publish_arm();

	if (started) {
		// uke_last_log_hook_entry() is called from csr_check and from bsd_init, and the STARTUP()
		// registration is a third path: one writer thread is all this needs, and the first call that
		// gets here owns it.
		return;
	}
	started = 1;
	// The Advanced Logger writer shares this entry point on purpose: this is the start path that the
	// bsd_init and csr_check hooks actually reach (see the note above), and both writers are in the
	// same archive, so there is nothing to resolve at run time.
	uke_adv_log_start();
	uke_last_log_beacon("UKELASTLOG-STARTUP-ENTERED");
	// The pram record runs unconditionally, and sheng-log no longer switches it on. Two reasons:
	// the boot argument does not fit (the command line is 998 of DarwinBoot's 1000 bytes, so a new
	// one costs a byte that is not there), and the record is what makes a kernel log readable without
	// a photograph - a diagnostic channel that has to be enabled by a boot arg is one that will be off
	// on the boot that mattered. sheng-log=1 now selects only the userdata (UFS) half below, which is
	// the experiment that reaches out to a controller before any kext runs.
#if UKE_LOG_USERDATA
	{
		uint32_t enabled = 0;

		if (PE_parse_boot_argn("sheng-log", &enabled, (int)sizeof(enabled))) {
			ukeShengLog = (enabled == 1);
		} else if (PE_parse_boot_argn("log", &enabled, (int)sizeof(enabled))) {
			ukeShengLog = (enabled == 1);
		}
	}
#endif
	if (kernel_thread_start_priority(uke_last_log_writer, NULL, BASEPRI_KERNEL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
		uke_last_log_beacon("UKELASTLOG-THREAD-STARTED");
	} else {
		uke_last_log_beacon("UKELASTLOG-THREAD-FAILED");
	}
	// No snapshot from here any more. This hook is STARTUP(EARLY_BOOT, ...), i.e. before any console
	// exists, and a fault there is a silent death: round b156 removed the pram node as a bisection and the
	// kernel came back to life with a panel message, so the early pram write is a prime suspect for it. The
	// writer thread below and the heartbeat's snapshot still cover everything after this point, and the
	// panic path covers the rest. If b159 proves the node alone is harmless, this can come back after the
	// first console text instead of at EARLY_BOOT.
}

STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, uke_last_log_start);
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, uke_crash_log_start);
