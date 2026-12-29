module;

#include <signal.h>

// DRM timeline syncobjs for linux-drm-syncobj-v1 (explicit sync): the client's timelines,
// imported once as handles on the compositor's DRM fd, and the operations the protocol needs
// on their points — is the acquire point signalled, wake me when it is (an eventfd the UI
// loop watches), signal a release point now, or signal it when a sync_file does. Wayland-free,
// and behind an ops table so the protocol logic is tested without a syncobj-capable driver.
// Bodies are in drm_timeline.cpp.

// Bodies of `lx.gfx:drm_timeline`. The libdrm calls are the ones Mutter uses
// (src/common/meta-drm-timeline.c): drmSyncobjEventfd with flags 0 (wake when *signalled*,
// not merely materialized), and a release point set from a sync_file through a temporary
// syncobj and drmSyncobjTransfer.

#include <errno.h>

#ifdef LUMEN_HAS_DRM
#include <xf86drm.h>
#include <sys/eventfd.h>
#endif
#include <fcntl.h>
#include <unistd.h>

export module lx.gfx:drm_timeline;

import std;

import lx.foundation;

import lx.trace;
export namespace lx::gfx {

/// The kernel operations, as plain functions (real libdrm ones from `drm_timeline_ops_for`;
/// a fake in tests). Each returns 0 or a negative errno.
struct drm_timeline_ops {
    int (*fd_to_handle)(void* user, int syncobj_fd, unsigned* handle) = nullptr;
    /// `*signalled` = whether `point` has signalled (never blocks). `deadline_ns` (0: none):
    /// a dma-fence deadline hint on its fence (DRM_SYNCOBJ_WAIT_FLAGS_WAIT_DEADLINE, Linux
    /// 6.4; an older kernel refuses the flag with -EINVAL).
    int (*query)(void* user, unsigned handle, unsigned long long point,
                 unsigned long long deadline_ns, bool* signalled) = nullptr;
    /// Makes `eventfd` readable once `point` has signalled (DRM_IOCTL_SYNCOBJ_EVENTFD, flags 0).
    int (*eventfd)(void* user, unsigned handle, unsigned long long point, int eventfd) = nullptr;
    int (*signal)(void* user, unsigned handle, unsigned long long point) = nullptr;
    /// Attaches `sync_file`'s fence at `point` (a temporary syncobj, then a transfer).
    int (*import_sync_file)(void* user, unsigned handle, unsigned long long point,
                            int sync_file) = nullptr;
    /// Replaces the fence of the binary syncobj `handle` with `sync_file`'s fence
    /// (DRM_IOCTL_SYNCOBJ_IMPORT_SYNC_FILE on `handle` directly — no temporary syncobj).
    int (*import_binary)(void* user, unsigned handle, int sync_file) = nullptr;
    /// Transfers the binary syncobj `src`'s fence onto `point` of the timeline syncobj
    /// `dst` (DRM_IOCTL_SYNCOBJ_TRANSFER) — Mutter's release-point shape.
    int (*transfer)(void* user, unsigned dst, unsigned long long point, unsigned src) = nullptr;
    void (*destroy)(void* user, unsigned handle) = nullptr;
    void* user = nullptr;
    /// A new syncobj: client side (a window's swapchain's timeline fd to send to the
    /// compositor, wp_linux_drm_syncobj_manager_v1.import_timeline) and the release-fence
    /// mailbox's persistent fence holder.
    int (*create)(void* user, unsigned* handle) = nullptr;
    int (*handle_to_fd)(void* user, unsigned handle, int* fd) = nullptr;
};

/// The real ops on `drm_fd` (borrowed). Empty ops without libdrm.
[[nodiscard]] drm_timeline_ops drm_timeline_ops_for(int drm_fd);
/// Whether explicit sync can be offered on `drm_fd`: timeline syncobjs
/// (DRM_CAP_SYNCOBJ_TIMELINE) and DRM_IOCTL_SYNCOBJ_EVENTFD (probed with handle 0, which a
/// kernel that has the ioctl answers with ENOENT — wlroots' and Mutter's probe).
[[nodiscard]] bool drm_timeline_supported(int drm_fd);

/// Imported timelines, refcounted: a wp_linux_drm_syncobj_timeline_v1 holds one reference,
/// every point set from it another until that point is used ("timeline points ... are not
/// unset" by destroying the object). UI affinity; fixed table.
class drm_timeline_table {
public:
    static constexpr unsigned k_max = 256;

    drm_timeline_table() = default;
    ~drm_timeline_table();
    drm_timeline_table(const drm_timeline_table&) = delete;
    drm_timeline_table& operator=(const drm_timeline_table&) = delete;

    void bind(const drm_timeline_ops& ops) { ops_ = ops; }
    [[nodiscard]] bool bound() const { return ops_.fd_to_handle != nullptr; }

    /// Imports a syncobj fd (always closed) as a timeline with one reference. Returns its
    /// id (> 0), or an error (`drm_err::timeline_failed`: not a syncobj; or the table is full).
    [[nodiscard]] lx::result<unsigned> import(int syncobj_fd);
    void ref(unsigned id);
    void unref(unsigned id);
    [[nodiscard]] unsigned live() const { return live_; }

    /// `deadline_ns` (CLOCK_MONOTONIC, 0: none) hints when the point is needed, on the
    /// same query. A kernel that refuses the hint is asked again without it, and not again.
    [[nodiscard]] lx::result<bool> signalled(unsigned id, unsigned long long point,
                                             unsigned long long deadline_ns = 0) const;
    [[nodiscard]] bool deadline_hints() const { return !deadline_off_; }
    [[nodiscard]] lx::result<void> notify(unsigned id, unsigned long long point, int eventfd) const;
    [[nodiscard]] lx::result<void> signal(unsigned id, unsigned long long point) const;
    /// Signals `point` when `sync_file` does (`sync_file` borrowed). Without a fence (-1) the
    /// point is signalled now.
    [[nodiscard]] lx::result<void> signal_after(unsigned id, unsigned long long point,
                                                int sync_file) const;
    /// Signals `point` of timeline `id` when the binary syncobj `src_handle` (the caller's —
    /// the release-fence mailbox's) does: one transfer, no fd exists on this path at all.
    [[nodiscard]] lx::result<void> signal_after_syncobj(unsigned id, unsigned long long point,
                                                        unsigned src_handle) const;

private:
    struct entry {
        unsigned handle = 0;
        unsigned refs = 0;
    };
    [[nodiscard]] const entry* find(unsigned id) const;
    drm_timeline_ops ops_{};
    entry entries_[k_max + 1]{};
    unsigned live_ = 0;
    /// The kernel refused WAIT_DEADLINE: queries go without a hint.
    mutable bool deadline_off_ = false;
};

/// The newest composite fence of a frame that sampled an explicit-sync buffer, published by
/// render and read by UI to signal release points: the GPU executes composites in order, so
/// the newest covers every earlier read. The fence is kept as a kernel object, not an fd:
/// render's `publish` takes ownership of the sync_file fd, imports it into one persistent
/// binary syncobj (newest replaces previous, Mutter's meta-drm-timeline shape) and closes
/// the fd before returning — no fence fd number is ever held across frames. It must not be:
/// under capture fd churn a held number went stale, was reused by a fresh client's accepted
/// socket, and the mailbox's next `close(old)` killed the connection (the Z7 portal flake;
/// line-level evidence in evidence/2026-11-15-vulkan-capture/). A kernel syncobj handle
/// cannot be closed by a stray `close()`. UI: `signal_after` transfers the syncobj onto a
/// client timeline point.
class release_fence_mailbox {
public:
    release_fence_mailbox() = default;
    ~release_fence_mailbox();
    release_fence_mailbox(const release_fence_mailbox&) = delete;
    release_fence_mailbox& operator=(const release_fence_mailbox&) = delete;

    /// The kernel ops (the DRM fd) to hold the fence with, once — alongside the timeline
    /// table's bind. Without them `publish` closes the fence and consumers signal at once.
    void bind(const drm_timeline_ops& ops) {
        std::lock_guard lock{mutex_};
        ops_ = ops;
    }
    /// Render: takes ownership of `sync_file` (imported, then closed — the fd never leaves
    /// this call). `frame` names the composite it came from.
    void publish(int sync_file, unsigned frame);
    /// UI: signals `point` of client timeline `id` (in `timelines`) when the newest
    /// composite fence has. With nothing published — or no kernel ops — the point is
    /// signalled now (the composite blocked until done: nothing to wait for).
    [[nodiscard]] lx::result<void> signal_after(const drm_timeline_table& timelines, unsigned id,
                                                unsigned long long point) const;
    /// Whether render should publish (some explicit-sync surface exists). UI sets, render
    /// reads; a stale read costs one fence import before a release that then waits the
    /// previous composite — after render's low-water mark, which already passed the frame.
    void set_wanted(bool wanted) { wanted_.store(wanted, std::memory_order_relaxed); }
    [[nodiscard]] bool wanted() const { return wanted_.load(std::memory_order_relaxed); }

private:
    mutable std::mutex mutex_{};
    drm_timeline_ops ops_{};
    /// The persistent binary syncobj holding the newest composite fence (0: none yet).
    unsigned syncobj_ = 0;
    unsigned frame_ = 0;
    std::atomic<bool> wanted_{false};
};

} // namespace lx::gfx

namespace lx::gfx {

namespace {

constexpr lx::trace::category log_timeline{"gfx"};

lx::error timeline_error(const char* message) {
    return lx::make_error(lx::drm_err::timeline_failed, message);
}

#ifdef LUMEN_HAS_DRM
int fd_of(void* user) { return static_cast<int>(reinterpret_cast<long>(user)); }

int real_fd_to_handle(void* user, int syncobj_fd, unsigned* handle) {
    std::uint32_t h = 0;
    const int r = drmSyncobjFDToHandle(fd_of(user), syncobj_fd, &h);
    *handle = h;
    return r != 0 ? -errno : 0;
}

/// DRM_IOCTL_SYNCOBJ_TIMELINE_WAIT's argument with `deadline_nsec` (Linux 6.4), declared
/// here so older uapi headers build; an older kernel copies the prefix it knows.
struct timeline_wait_args {
    std::uint64_t handles;
    std::uint64_t points;
    std::int64_t timeout_nsec;
    std::uint32_t count_handles;
    std::uint32_t flags;
    std::uint32_t first_signaled;
    std::uint32_t pad;
    std::uint64_t deadline_nsec;
};
constexpr std::uint32_t k_wait_deadline = 1u << 3; // DRM_SYNCOBJ_WAIT_FLAGS_WAIT_DEADLINE

int real_query(void* user, unsigned handle, unsigned long long point,
               unsigned long long deadline_ns, bool* signalled) {
    std::uint32_t h = handle;
    std::uint64_t p = point;
    // Timeout 0 with WAIT_FOR_SUBMIT: an unmaterialized point is "not yet", not an error.
    // The deadline is set on the point's fence before the (zero) wait.
    timeline_wait_args args{};
    args.handles = reinterpret_cast<std::uintptr_t>(&h);
    args.points = reinterpret_cast<std::uintptr_t>(&p);
    args.count_handles = 1;
    args.flags = DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT | (deadline_ns ? k_wait_deadline : 0);
    args.deadline_nsec = deadline_ns;
    if (drmIoctl(fd_of(user), DRM_IOWR(0xCA, timeline_wait_args), &args) == 0) {
        *signalled = true;
        return 0;
    }
    if (errno == ETIME || errno == ETIMEDOUT) {
        *signalled = false;
        return 0;
    }
    return -errno;
}

int real_eventfd(void* user, unsigned handle, unsigned long long point, int efd) {
    return drmSyncobjEventfd(fd_of(user), handle, point, efd, 0) != 0 ? -errno : 0;
}

int real_signal(void* user, unsigned handle, unsigned long long point) {
    std::uint32_t h = handle;
    std::uint64_t p = point;
    return drmSyncobjTimelineSignal(fd_of(user), &h, &p, 1) != 0 ? -errno : 0;
}

int real_import_sync_file(void* user, unsigned handle, unsigned long long point, int sync_file) {
    const int fd = fd_of(user);
    std::uint32_t tmp = 0;
    if (drmSyncobjCreate(fd, 0, &tmp) != 0)
        return -errno;
    int r = drmSyncobjImportSyncFile(fd, tmp, sync_file);
    if (r == 0)
        r = drmSyncobjTransfer(fd, handle, point, tmp, 0, 0);
    const int err = r != 0 ? -errno : 0;
    drmSyncobjDestroy(fd, tmp);
    return err;
}

int real_import_binary(void* user, unsigned handle, int sync_file) {
    return drmSyncobjImportSyncFile(fd_of(user), handle, sync_file) != 0 ? -errno : 0;
}

int real_transfer(void* user, unsigned dst, unsigned long long point, unsigned src) {
    return drmSyncobjTransfer(fd_of(user), dst, point, src, 0, 0) != 0 ? -errno : 0;
}

void real_destroy(void* user, unsigned handle) { (void)drmSyncobjDestroy(fd_of(user), handle); }

int real_create(void* user, unsigned* handle) {
    std::uint32_t h = 0;
    const int r = drmSyncobjCreate(fd_of(user), 0, &h);
    *handle = h;
    return r != 0 ? -errno : 0;
}

int real_handle_to_fd(void* user, unsigned handle, int* fd) {
    return drmSyncobjHandleToFD(fd_of(user), handle, fd) != 0 ? -errno : 0;
}
#endif

} // namespace

drm_timeline_ops drm_timeline_ops_for(int drm_fd) {
    drm_timeline_ops ops{};
#ifdef LUMEN_HAS_DRM
    if (drm_fd < 0)
        return ops;
    ops.fd_to_handle = &real_fd_to_handle;
    ops.query = &real_query;
    ops.eventfd = &real_eventfd;
    ops.signal = &real_signal;
    ops.import_binary = &real_import_binary;
    ops.transfer = &real_transfer;
    ops.import_sync_file = &real_import_sync_file;
    ops.destroy = &real_destroy;
    ops.create = &real_create;
    ops.handle_to_fd = &real_handle_to_fd;
    ops.user = reinterpret_cast<void*>(static_cast<long>(drm_fd));
#else
    (void)drm_fd;
#endif
    return ops;
}

bool drm_timeline_supported(int drm_fd) {
#ifdef LUMEN_HAS_DRM
    if (drm_fd < 0)
        return false;
    std::uint64_t cap = 0;
    if (drmGetCap(drm_fd, DRM_CAP_SYNCOBJ_TIMELINE, &cap) != 0 || cap == 0)
        return false;
    const int efd = ::eventfd(0, EFD_CLOEXEC);
    if (efd < 0)
        return false;
    const int r = drmSyncobjEventfd(drm_fd, 0, 0, efd, 0);
    const int err = r != 0 ? errno : 0;
    ::close(efd);
    return r != 0 && err == ENOENT;
#else
    (void)drm_fd;
    return false;
#endif
}

// ── drm_timeline_table ─────────────────────────────────────────────────────

drm_timeline_table::~drm_timeline_table() {
    for (unsigned i = 1; i <= k_max; ++i)
        if (entries_[i].refs && ops_.destroy)
            ops_.destroy(ops_.user, entries_[i].handle);
}

const drm_timeline_table::entry* drm_timeline_table::find(unsigned id) const {
    return id >= 1 && id <= k_max && entries_[id].refs ? &entries_[id] : nullptr;
}

lx::result<unsigned> drm_timeline_table::import(int syncobj_fd) {
    unsigned handle = 0;
    const int r = ops_.fd_to_handle ? ops_.fd_to_handle(ops_.user, syncobj_fd, &handle) : -ENODEV;
    if (syncobj_fd >= 0)
        ::close(syncobj_fd);
    if (r != 0)
        return timeline_error("drm timeline: not a syncobj fd");
    for (unsigned i = 1; i <= k_max; ++i) {
        if (entries_[i].refs)
            continue;
        entries_[i].handle = handle;
        entries_[i].refs = 1;
        ++live_;
        return i;
    }
    if (ops_.destroy)
        ops_.destroy(ops_.user, handle);
    return timeline_error("drm timeline: table full");
}

void drm_timeline_table::ref(unsigned id) {
    if (id >= 1 && id <= k_max && entries_[id].refs)
        ++entries_[id].refs;
}

void drm_timeline_table::unref(unsigned id) {
    if (id < 1 || id > k_max || entries_[id].refs == 0)
        return;
    if (--entries_[id].refs != 0)
        return;
    if (ops_.destroy)
        ops_.destroy(ops_.user, entries_[id].handle);
    entries_[id] = {};
    --live_;
}

lx::result<bool> drm_timeline_table::signalled(unsigned id, unsigned long long point,
                                               unsigned long long deadline_ns) const {
    const entry* e = find(id);
    if (!e || !ops_.query)
        return timeline_error("drm timeline: unknown timeline");
    bool done = false;
    const bool hint = deadline_ns != 0 && !deadline_off_;
    int r = ops_.query(ops_.user, e->handle, point, hint ? deadline_ns : 0, &done);
    if (r == -EINVAL && hint) {
        // Before Linux 6.4 WAIT_DEADLINE is an unknown flag. Answered without it, it was the
        // flag that was refused: no more hints.
        r = ops_.query(ops_.user, e->handle, point, 0, &done);
        if (r == 0) {
            deadline_off_ = true;
            log_timeline.debug("syncobj WAIT_DEADLINE refused (Linux < 6.4): acquire points "
                               "are not deadline-hinted");
        }
    }
    if (r != 0)
        return timeline_error("drm timeline: point query failed");
    return done;
}

lx::result<void> drm_timeline_table::notify(unsigned id, unsigned long long point,
                                            int eventfd) const {
    const entry* e = find(id);
    if (!e || !ops_.eventfd)
        return timeline_error("drm timeline: unknown timeline");
    if (ops_.eventfd(ops_.user, e->handle, point, eventfd) != 0)
        return timeline_error("drm timeline: SYNCOBJ_EVENTFD failed");
    return {};
}

lx::result<void> drm_timeline_table::signal(unsigned id, unsigned long long point) const {
    const entry* e = find(id);
    if (!e || !ops_.signal)
        return timeline_error("drm timeline: unknown timeline");
    if (ops_.signal(ops_.user, e->handle, point) != 0)
        return timeline_error("drm timeline: signal failed");
    return {};
}

lx::result<void> drm_timeline_table::signal_after(unsigned id, unsigned long long point,
                                                  int sync_file) const {
    if (sync_file < 0)
        return signal(id, point);
    const entry* e = find(id);
    if (!e || !ops_.import_sync_file)
        return timeline_error("drm timeline: unknown timeline");
    if (ops_.import_sync_file(ops_.user, e->handle, point, sync_file) != 0)
        return timeline_error("drm timeline: sync_file transfer failed");
    return {};
}

lx::result<void> drm_timeline_table::signal_after_syncobj(unsigned id, unsigned long long point,
                                                          unsigned src_handle) const {
    const entry* e = find(id);
    if (!e || !ops_.transfer)
        return timeline_error("drm timeline: unknown timeline");
    if (ops_.transfer(ops_.user, e->handle, point, src_handle) != 0)
        return timeline_error("drm timeline: syncobj transfer failed");
    return {};
}

// ── release_fence_mailbox ──────────────────────────────────────────────────

release_fence_mailbox::~release_fence_mailbox() {
    if (syncobj_ && ops_.destroy)
        ops_.destroy(ops_.user, syncobj_);
}

void release_fence_mailbox::publish(int sync_file, unsigned frame) {
    if (sync_file < 0)
        return;
    std::lock_guard lock{mutex_};
    frame_ = frame;
    if (!ops_.create || !ops_.import_binary) {
        // No kernel ops bound: the fence cannot be kept — consumers signal at once.
        ::close(sync_file);
        return;
    }
    if (syncobj_ == 0 && ops_.create(ops_.user, &syncobj_) != 0) {
        syncobj_ = 0;
        ::close(sync_file);
        return;
    }
    // Newest wins (a binary syncobj holds one fence; the import replaces it). The fd is
    // closed before returning whatever happened: it never leaves this call, so no number
    // of it can be closed again later by anyone.
    const int imported = ops_.import_binary(ops_.user, syncobj_, sync_file);
    if (imported != 0)
        log_timeline.debug("release-fence import refused ({}): release points wait the "
                           "previous composite", imported);
    ::close(sync_file);
}

lx::result<void> release_fence_mailbox::signal_after(const drm_timeline_table& timelines,
                                                     unsigned id, unsigned long long point) const {
    std::lock_guard lock{mutex_};
    if (syncobj_ == 0)
        // Nothing published (the composite blocked until done): nothing to wait for.
        return timelines.signal(id, point);
    return timelines.signal_after_syncobj(id, point, syncobj_);
}

} // namespace lx::gfx
