// Private Old 3DS capture. Keep the original Citro3D VBlank callback and the
// original libctru swap call. Record GSP acknowledgements into bounded RAM.
namespace display_capture {
struct Refresh {
    std::uint64_t tick;
    unsigned number, window, submissions, replaced;
    bool pending, coherent;
};
constexpr unsigned capacity = 6144;
static Refresh samples[capacity];
static std::atomic<unsigned> count{0}, writing{0}, submissions{0}, replaced{0};
static unsigned refresh_number;
static std::atomic<bool> overflow{false};
static_assert(std::atomic<unsigned>::is_always_lock_free);

void on_refresh(void* data) {
    // Citro3D's installed callback takes a null argument.
    reinterpret_cast<ThreadFunc>(data)(nullptr);
    const unsigned number = ++refresh_number;
    const unsigned window = active_window.load();
    if (!window) return;
    const unsigned index = count.load(std::memory_order_relaxed);
    if (index == capacity) {
        overflow.store(true);
        return;
    }
    const auto tick = svcGetSystemTick();
    const auto first = submissions.load();
    const bool idle = writing.load() == 0;
    const bool pending = gspIsPresentPending(GSP_SCREEN_TOP);
    const auto dropped = replaced.load();
    const bool stable = idle && !writing.load() && first == submissions.load() && window == active_window.load();
    samples[index] = {tick, number, window, first, dropped, pending, stable};
    count.store(index + 1, std::memory_order_release);
}

bool save() {
    const auto size = count.load(std::memory_order_acquire);
    FILE* f = std::fopen(FT_OUTPUT "/display.csv", "wb");
    if (!f) return false;
    bool ok = std::fputs("refresh,window,tick,top_submissions,replaced_before_ack,pending,coherent\n", f) >= 0;
    bool progress = false;
    for (unsigned i = 0; i < size; ++i) {
        const auto& r = samples[i];
        progress |= r.coherent && !r.pending && r.submissions != samples[0].submissions;
        if (std::fprintf(f, "%u,%u,%llu,%u,%u,%u,%u\n", r.number, r.window,
                static_cast<unsigned long long>(r.tick), r.submissions, r.replaced,
                unsigned(r.pending), unsigned(r.coherent)) < 0) ok = false;
    }
    return std::fclose(f) == 0 && ok && progress && !overflow.load();
}
}

extern "C" void __real_gspSetEventCallback(GSPGPU_Event, ThreadFunc, void*, bool);
extern "C" void __wrap_gspSetEventCallback(GSPGPU_Event id, ThreadFunc callback, void* data, bool once) {
    if (id == GSPGPU_EVENT_VBlank0 && callback && !data && !once) {
        __real_gspSetEventCallback(id, display_capture::on_refresh, reinterpret_cast<void*>(callback), false);
    } else {
        __real_gspSetEventCallback(id, callback, data, once);
    }
}

extern "C" bool __real_gspPresentBuffer(unsigned, unsigned, const void*, const void*, u32, u32);
extern "C" bool __wrap_gspPresentBuffer(unsigned screen, unsigned swap, const void* left,
                                        const void* right, u32 stride, u32 mode) {
    if (screen != GSP_SCREEN_TOP)
        return __real_gspPresentBuffer(screen, swap, left, right, stride, mode);
    using namespace display_capture;
    writing.fetch_add(1);
    const bool overwritten = __real_gspPresentBuffer(screen, swap, left, right, stride, mode);
    if (overwritten) replaced.fetch_add(1);
    submissions.fetch_add(1);
    writing.fetch_sub(1);
    return overwritten;
}
