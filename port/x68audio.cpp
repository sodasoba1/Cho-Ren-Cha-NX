// x68audio.cpp: X68000 audio for the Cho Ren Sha host.
//   - YM2151 through ymfm (4 MHz, 62500 Hz native rate)
//   - MSM6258 ADPCM voice for IOCS _ADPCMOUT (OKI ADPCM, low nibble first)
// Samples are generated on demand up to a time given in YM2151 clocks, so
// register writes keep the timing the CPU emulation gives them.
#include "ymfm_opm.h"
#include <vector>
#include <cstdio>
#include <cstdint>
#include <cmath>
#include <cstdlib>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <deque>
#include <atomic>
#include <chrono>
#include <string>
extern "C" void log_printf(const char *fmt, ...);
#ifdef X68_HAVE_MDX
#include <mxdrv.h>
#include <mxdrv_context.h>
#include <mdx_util.h>
#endif

static ymfm::ymfm_interface g_intf;
static ymfm::ym2151 *g_chip;
// Threading: the CPU thread only queues commands (register writes and "render up to clock T", each stamped with its sample index);
// a worker thread runs ymfm and the ADPCM voice and appends to g_pcm. The generated samples are the same as when run inline.
static std::mutex g_pm;                // guards g_pcm / g_rd / g_frac
static std::vector<int16_t> g_wbuf;    // worker-local, flushed to g_pcm
static std::vector<int16_t> g_pcm;     // pending interleaved stereo, 62500 Hz (consumed by aud_read)
static size_t g_rd;                    // read index (in int16 units) into g_pcm
static double g_frac;                  // resampler position between frames
static std::atomic<int> g_adpcm_pct{100}, g_cubic{1};   // set from the frontend: ADPCM voice level (%), resampler
static bool g_cap; static std::vector<int16_t> g_capbuf;
static uint64_t g_samples;
static uint32_t g_rate;

// MDX music (Windows-style): MXDRV + X68Sound from portable_mdx render the song at MDX_RATE in the worker, in step with the 62.5 kHz
// stream (MDX_RATE/g_rate frames per emulated sample), into g_mdx; aud_read mixes it in at the same source position.
#define MDX_RATE 48000
static const double MDX_GAIN = 1.12;   // X68Sound plays ~0.85-0.93x as loud as our ymfm path (same song, median / p90 window RMS)
static std::atomic<int> g_mdx_on{0};   // read by the worker (FM mute) and aud_read
static std::vector<int16_t> g_mdx;     // interleaved stereo at MDX_RATE, guarded by g_pm
static size_t g_mrd; static double g_mfrac, g_macc;
#ifdef X68_HAVE_MDX
static MxdrvContext g_mctx; static bool g_mstarted, g_mplaying;
static std::vector<uint8_t> g_mdxdata;
static void mdx_load_play(const char *path)
{
    g_mplaying = false;
    if (!g_mstarted) return;
    MXDRV_Stop(&g_mctx);
    if (!path) return;
    FILE *f = fopen(path, "rb"); if (!f) { log_printf("[mdx] cannot open %s", path); return; }
    std::vector<uint8_t> img; uint8_t b[4096]; size_t k; while ((k = fread(b, 1, sizeof b, f)) > 0) img.insert(img.end(), b, b + k); fclose(f);
    uint32_t mb = 0, pb = 0;
    if (!MdxGetRequiredBufferSize(img.data(), (uint32_t)img.size(), 0, &mb, &pb)) { log_printf("[mdx] bad file %s", path); return; }
    g_mdxdata.assign(mb, 0);
    if (!MdxUtilCreateMdxPdxBuffer(img.data(), (uint32_t)img.size(), NULL, 0, g_mdxdata.data(), mb, NULL, 0)) { log_printf("[mdx] bad file %s", path); return; }
    if (MXDRV_SetData2(&g_mctx, g_mdxdata.data(), mb, NULL, 0) != 0) { log_printf("[mdx] SetData failed %s", path); return; }
    MXDRV_Play2(&g_mctx); g_mplaying = true;
    log_printf("[mdx] play %s", path);
}
static void mdx_produce(uint64_t n62)   // worker: render the MDX frames that correspond to n62 more emulated samples
{
    if (!g_mdx_on.load()) { g_macc = 0; return; }
    g_macc += (double)n62 * MDX_RATE / g_rate;
    int n = (int)g_macc; if (n <= 0) return; g_macc -= n;
    static std::vector<int16_t> tmp; tmp.assign((size_t)n * 2, 0);
    if (g_mstarted && g_mplaying && g_mdx_on.load()) MXDRV_GetPCM(&g_mctx, tmp.data(), n);
    std::lock_guard<std::mutex> lk(g_pm); g_mdx.insert(g_mdx.end(), tmp.begin(), tmp.end());
}
#else
static void mdx_load_play(const char *) {}
static void mdx_produce(uint64_t) {}
#endif
static std::string g_bgm_path; static bool g_bgm_have;   // last song the game started (CPU thread)


static int diff_lookup[49 * 16];
static const int index_shift[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

struct Voice {
    std::vector<uint8_t> data;
    uint32_t pos;         // nibble index
    int signal, step;
    double phase, inc;
    int pan;              // bit0 left, bit1 right
    bool on;
} g_voice;

static void make_tables()
{
    static const int nbl2bit[16][4] = {
        {1, 0, 0, 0}, {1, 0, 0, 1}, {1, 0, 1, 0}, {1, 0, 1, 1},
        {1, 1, 0, 0}, {1, 1, 0, 1}, {1, 1, 1, 0}, {1, 1, 1, 1},
        {-1, 0, 0, 0}, {-1, 0, 0, 1}, {-1, 0, 1, 0}, {-1, 0, 1, 1},
        {-1, 1, 0, 0}, {-1, 1, 0, 1}, {-1, 1, 1, 0}, {-1, 1, 1, 1}};
    for (int step = 0; step <= 48; step++) {
        int stepval = (int)floor(16.0 * pow(11.0 / 10.0, (double)step));
        for (int nib = 0; nib < 16; nib++)
            diff_lookup[step * 16 + nib] = nbl2bit[nib][0] *
                (stepval * nbl2bit[nib][1] + stepval / 2 * nbl2bit[nib][2] +
                 stepval / 4 * nbl2bit[nib][3] + stepval / 8);
    }
}

// ADPCM voice end / cut-off: the DAC level would jump straight to 0 (or to the new voice's start), a click of up to ~-18 dBFS.
// The last output level is kept as a tail that decays to 0 in a few ms instead.
static double g_tail[2];   // left, right
static void voice_stop()
{
    if (g_voice.on) { double v = (g_voice.signal & ~3) * 8.0; if (g_voice.pan & 1) g_tail[0] += v; if (g_voice.pan & 2) g_tail[1] += v; }
    g_voice.on = false;
}
static void voice_advance()
{
    if (g_voice.pos >= g_voice.data.size() * 2) { voice_stop(); return; }
    uint8_t b = g_voice.data[g_voice.pos >> 1];
    int nib = (g_voice.pos & 1) ? (b >> 4) : (b & 15);
    g_voice.pos++;
    g_voice.signal += diff_lookup[g_voice.step * 16 + nib];
    if (g_voice.signal > 2047) g_voice.signal = 2047;
    if (g_voice.signal < -2048) g_voice.signal = -2048;
    g_voice.step += index_shift[nib & 7];
    if (g_voice.step < 0) g_voice.step = 0;
    if (g_voice.step > 48) g_voice.step = 48;
}

// Soft limiter above -2.5 dBFS: FM music plus a loud ADPCM voice can exceed 16 bits once the ADPCM level is raised.
// Below the knee the samples are unchanged.
static inline int32_t soft_limit(int32_t x)
{
    const double knee = 24576.0, room = 8191.0;
    double a = x < 0 ? -(double)x : (double)x;
    if (a <= knee) return x;
    a = knee + room * tanh((a - knee) / room);
    return (int32_t)(x < 0 ? -a : a);
}

static void gen_one()
{
    int32_t l = 0, r = 0;
    if (!g_mdx_on.load(std::memory_order_relaxed)) { ymfm::ym2151::output_data o; g_chip->generate(&o, 1); l = o.data[0] / 2; r = o.data[1] / 2; }   // MDX mode: MCDRV's FM is muted (register writes still applied)
    int pct = g_adpcm_pct.load(std::memory_order_relaxed);
    for (int ch = 0; ch < 2; ch++) if (g_tail[ch] != 0.0) {   // decay time constant 200 samples (3.2 ms at 62.5 kHz)
        (ch ? r : l) += (int32_t)(g_tail[ch] * pct / 100);
        g_tail[ch] *= 0.995; if (g_tail[ch] > -1.0 && g_tail[ch] < 1.0) g_tail[ch] = 0.0;
    }
    if (g_voice.on) {
        int s = (g_voice.signal & ~3) * 8;     // 10-bit DAC, mono
        if (g_voice.pan & 1) l += s * pct / 100;
        if (g_voice.pan & 2) r += s * pct / 100;
        g_voice.phase += g_voice.inc;
        while (g_voice.phase >= 1.0 && g_voice.on) { g_voice.phase -= 1.0; voice_advance(); }
    }
    l = soft_limit(l); r = soft_limit(r);
    if (l > 32767) l = 32767; if (l < -32768) l = -32768;
    if (r > 32767) r = 32767; if (r < -32768) r = -32768;
    g_wbuf.push_back((int16_t)l);
    g_wbuf.push_back((int16_t)r);
    if (g_cap) { g_capbuf.push_back((int16_t)l); g_capbuf.push_back((int16_t)r); }
    g_samples++;
}


struct Cmd { int type; uint64_t target; int reg, val; std::vector<uint8_t> data; int rate_idx, pan; std::string path; };   // 0 render, 1 opm write, 2 adpcm start, 3 mdx play (path, empty = none), 4 mdx stop, 5 mdx fade (val)
static std::deque<Cmd> g_q; static std::mutex g_qm; static std::condition_variable g_qcv, g_donecv;
static uint64_t g_submitted; static uint64_t g_done;                 // guarded by g_qm
static std::thread g_th; static bool g_threaded, g_quit; static bool g_shadow_on;

static void flush_wbuf()
{
    if (g_wbuf.empty()) return;
    std::lock_guard<std::mutex> lk(g_pm);
    g_pcm.insert(g_pcm.end(), g_wbuf.begin(), g_wbuf.end());
    g_wbuf.clear();
}
static void do_render(uint64_t target) { uint64_t s0 = g_samples; while (g_samples < target) { gen_one(); if (g_wbuf.size() >= 4096) flush_wbuf(); } if (g_samples > s0) mdx_produce(g_samples - s0); }
static void adpcm_start_impl(const uint8_t *d, uint32_t len, int rate_idx, int pan)
{
    static const double rates[5] = {3906.25, 5208.33, 7812.5, 10416.67, 15625.0};
    if (rate_idx < 0) rate_idx = 0;
    if (rate_idx > 4) rate_idx = 4;
    voice_stop();
    if (!pan || !len) return;
    g_voice.data.assign(d, d + len);
    g_voice.pos = 0; g_voice.signal = -2; g_voice.step = 0; g_voice.phase = 0;
    g_voice.inc = rates[rate_idx] / (double)g_rate; g_voice.pan = pan; g_voice.on = true;
}
static double g_wsum, g_wmax; static unsigned g_wn, g_qmax;      // worker busy time per render command; guarded by g_qm
static void run_cmd(Cmd &c)
{
    if (c.type == 0) {
        auto t0 = std::chrono::steady_clock::now(); do_render(c.target);
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::lock_guard<std::mutex> lk(g_qm); g_wsum += ms; if (ms > g_wmax) g_wmax = ms; g_wn++;
    }
    else if (c.type == 1) { do_render(c.target); g_chip->write_address((uint8_t)c.reg); g_chip->write_data((uint8_t)c.val); }
    else if (c.type == 2) adpcm_start_impl(c.data.data(), (uint32_t)c.data.size(), c.rate_idx, c.pan);
    else if (c.type == 3) mdx_load_play(c.path.empty() ? NULL : c.path.c_str());
#ifdef X68_HAVE_MDX
    else if (c.type == 4) { if (g_mstarted) MXDRV_Stop(&g_mctx); g_mplaying = false; }
    else if (c.type == 5) { if (g_mstarted && g_mplaying) MXDRV_Fadeout2(&g_mctx, c.val); }
#endif
}
#ifdef __SWITCH__
#include <switch.h>
// A new thread starts on the process's default core, i.e. the same one the CPU thread uses. Move the worker to another core the process
// is allowed to use (the allowed set is read at run time, not assumed).
static void pin_worker()
{
    u64 allowed = 0; Result rc = svcGetInfo(&allowed, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
    int here = (int)svcGetCurrentProcessorNumber(), pick = -1;
    if (R_SUCCEEDED(rc)) for (int c = 0; c < 4; c++) if ((allowed >> c & 1) && c != here) { pick = c; break; }
    if (pick >= 0) rc = svcSetThreadCoreMask(CUR_THREAD_HANDLE, pick, (u32)(1u << pick));
    log_printf("[audio] worker: allowed core mask 0x%llx, cpu thread on core %d, worker -> core %d (rc=0x%x)\n", (unsigned long long)allowed, here, pick, (unsigned)rc);
}
#else
static void pin_worker() {}
#endif
static void worker()
{
    pin_worker();
    for (;;) {
        Cmd c;
        { std::unique_lock<std::mutex> lk(g_qm); g_qcv.wait(lk, [] { return !g_q.empty() || g_quit; });
          if (g_q.empty()) return; c = std::move(g_q.front()); g_q.pop_front(); }
        run_cmd(c);
        bool idle; { std::lock_guard<std::mutex> lk(g_qm); g_done++; idle = g_q.empty(); }
        if (idle) { flush_wbuf(); g_donecv.notify_all(); }
    }
}
static void submit(Cmd &&c)
{
    if (!g_threaded) { run_cmd(c); flush_wbuf(); return; }
    std::unique_lock<std::mutex> lk(g_qm);
    g_donecv.wait(lk, [] { return g_q.size() < 2048; });   // back-pressure
    g_q.push_back(std::move(c)); g_submitted++; if (g_q.size() > g_qmax) g_qmax = (unsigned)g_q.size(); lk.unlock(); g_qcv.notify_one();
}
static void aud_wait_idle()
{
    if (!g_threaded) return;
    std::unique_lock<std::mutex> lk(g_qm);
    g_donecv.wait(lk, [] { return g_done == g_submitted; });
}

extern "C" {

void aud_init(void)
{
    make_tables();
    g_chip = new ymfm::ym2151(g_intf);
    g_chip->reset();
    g_rate = g_chip->sample_rate(4000000);
    g_samples = 0; g_rd = 0; g_frac = 0;
    g_voice.on = false; g_shadow_on = false; g_tail[0] = g_tail[1] = 0.0;
#ifdef X68_HAVE_MDX
    if (MxdrvContext_Initialize(&g_mctx, 4 * 1024 * 1024)) {
        int rc = MXDRV_Start(&g_mctx, MDX_RATE, 0, 0, 0, 256 * 1024, 64 * 1024, 0);
        g_mstarted = rc == 0; if (g_mstarted) { MXDRV_PCM8Enable(&g_mctx, 0); MXDRV_TotalVolume(&g_mctx, 256); }
        log_printf("[mdx] MXDRV_Start(%d Hz) = %d", MDX_RATE, rc);
    } else log_printf("[mdx] context init failed");
#endif
    const char *e = getenv("X68_AUDIO_THREAD");
    g_threaded = !(e && e[0] == '0');
    if (g_threaded) { g_quit = false; g_th = std::thread(worker); }
}

void aud_shutdown(void)
{
    if (!g_threaded) return;
    aud_wait_idle(); { std::lock_guard<std::mutex> lk(g_qm); g_quit = true; } g_qcv.notify_all(); g_th.join(); g_threaded = false;
}

void aud_sync(void) { aud_wait_idle(); }
void aud_set_adpcm_level(int pct) { g_adpcm_pct = pct; }
void aud_set_cubic(int on) { g_cubic = on; }

/* worker busy time per rendered frame since the last call, and the deepest command queue seen */
void aud_stats(double *avg_ms, double *max_ms, unsigned *qmax)
{
    std::lock_guard<std::mutex> lk(g_qm);
    *avg_ms = g_wn ? g_wsum / g_wn : 0.0; *max_ms = g_wmax; *qmax = g_qmax; g_wsum = g_wmax = 0; g_wn = g_qmax = 0;
}

void aud_render_until(double opm_clock)
{
    Cmd c{}; c.type = 0; c.target = (uint64_t)(opm_clock / 64.0); submit(std::move(c));
}

void aud_opm_write(double opm_clock, int reg, int val)
{
    Cmd c{}; c.type = 1; c.target = (uint64_t)(opm_clock / 64.0); c.reg = reg; c.val = val; submit(std::move(c));
}

void aud_adpcm_start(const uint8_t *d, uint32_t len, int rate_idx, int pan)
{
    Cmd c{}; c.type = 2; c.data.assign(d, d + len); c.rate_idx = rate_idx; c.pan = pan; submit(std::move(c));
    g_shadow_on = pan && len;
}

// The game polls this: only when a voice may be playing do we have to wait for the worker to catch up.
int aud_adpcm_busy(void)
{
    if (!g_shadow_on) return 0;
    aud_wait_idle();
    g_shadow_on = g_voice.on;
    return g_voice.on ? 1 : 0;
}

int aud_bgm_mdx_available(void)
{
#ifdef X68_HAVE_MDX
    return 1;
#else
    return 0;
#endif
}
static void bgm_cmd(int type, const char *path, int val) { Cmd c{}; c.type = type; if (path) c.path = path; c.val = val; submit(std::move(c)); }
void aud_bgm_play(const char *mdx_path)
{
    g_bgm_have = mdx_path != NULL; g_bgm_path = mdx_path ? mdx_path : "";
    if (g_mdx_on.load()) bgm_cmd(3, mdx_path, 0);
}
void aud_bgm_stop(void) { g_bgm_have = false; g_bgm_path.clear(); bgm_cmd(4, NULL, 0); }
void aud_bgm_fade(int mcdrv_speed)
{
    // MCDRV's fade speed is passed on as MXDRV's (default 19); the two scales were not compared.
    int v = mcdrv_speed > 0 && mcdrv_speed < 128 ? mcdrv_speed : 19;
    if (g_mdx_on.load()) bgm_cmd(5, NULL, v);
}
void aud_set_bgm_mdx(int on)
{
    on = on && aud_bgm_mdx_available();
    if (on == g_mdx_on.load()) return;
    aud_wait_idle(); g_mdx_on = on;
    { std::lock_guard<std::mutex> lk(g_pm); g_mdx.clear(); g_mrd = 0; g_mfrac = 0; }
    if (on) { if (g_bgm_have) bgm_cmd(3, g_bgm_path.c_str(), 0); }   // switched on mid-song: start the current song from its beginning
    else bgm_cmd(4, NULL, 0);
}

uint64_t aud_sample_count(void) { aud_wait_idle(); return g_samples; }
void aud_capture(int on) { aud_wait_idle(); g_cap = on != 0; }

static size_t avail_src() { return (g_pcm.size() - g_rd) / 2; }
int aud_available(int out_rate)
{
    std::lock_guard<std::mutex> lk(g_pm);
    size_t n = avail_src();
    if (n < 2) return 0;
    return (int)(((double)(n - 1) - g_frac) * out_rate / g_rate);
}
int aud_read(int16_t *out, int frames, int out_rate)
{
    std::lock_guard<std::mutex> lk(g_pm);
    double step = (double)g_rate / out_rate;
    bool cubic = g_cubic.load() != 0;
    int n = 0;
    while (n < frames) {
        size_t base = g_rd;
        if (avail_src() < (cubic ? 3 : 2)) break;      // cubic needs one more look-ahead frame
        double f = g_frac;
        const int16_t *a = &g_pcm[base], *b = a + 2;
        if (cubic) {
            const int16_t *p = base >= 2 ? a - 2 : a, *q = b + 2;   // previous / next-after-next frame (clamped at the start)
            for (int ch = 0; ch < 2; ch++) {                         // Catmull-Rom spline through p, a, b, q at position f between a and b
                double y0 = p[ch], y1 = a[ch], y2 = b[ch], y3 = q[ch];
                double v = y1 + 0.5 * f * ((y2 - y0) + f * ((2.0 * y0 - 5.0 * y1 + 4.0 * y2 - y3) + f * (3.0 * (y1 - y2) + y3 - y0)));
                out[2 * n + ch] = (int16_t)(v > 32767.0 ? 32767 : v < -32768.0 ? -32768 : (int)v);
            }
        } else {
            out[2 * n]     = (int16_t)(a[0] + (b[0] - a[0]) * f);
            out[2 * n + 1] = (int16_t)(a[1] + (b[1] - a[1]) * f);
        }
        if (g_mdx_on.load(std::memory_order_relaxed) && g_mdx.size() >= g_mrd + 4) {   // MDX frames at the same source position
            const int16_t *m = &g_mdx[g_mrd];
            for (int ch = 0; ch < 2; ch++) {
                int v = out[2 * n + ch] + (int)((m[ch] + (m[ch + 2] - m[ch]) * g_mfrac) * MDX_GAIN);
                out[2 * n + ch] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
            }
        }
        if (g_mdx_on.load(std::memory_order_relaxed) && g_mdx.size() >= g_mrd + 4) { g_mfrac += step * MDX_RATE / g_rate; while (g_mfrac >= 1.0 && g_mdx.size() >= g_mrd + 4) { g_mfrac -= 1.0; g_mrd += 2; } }
        n++;
        g_frac += step;
        while (g_frac >= 1.0) { g_frac -= 1.0; g_rd += 2; if (avail_src() < 2) break; }
    }
    if (g_rd > 65536) { size_t keep = g_rd - 2; g_pcm.erase(g_pcm.begin(), g_pcm.begin() + keep); g_rd = 2; }   // keep one frame of history for the cubic
    if (g_mrd > 65536) { g_mdx.erase(g_mdx.begin(), g_mdx.begin() + g_mrd); g_mrd = 0; }
    return n;
}

void aud_write_wav(const char *path)
{
    aud_wait_idle();
    FILE *f = fopen(path, "wb");
    if (!f) return;
    uint32_t frames = (uint32_t)(g_capbuf.size() / 2), rate = g_rate;
    auto p16 = [&](uint16_t v) { fputc(v & 255, f); fputc(v >> 8, f); };
    auto p32 = [&](uint32_t v) { p16(v & 0xFFFF); p16(v >> 16); };
    fwrite("RIFF", 1, 4, f); p32(36 + frames * 4); fwrite("WAVEfmt ", 1, 8, f);
    p32(16); p16(1); p16(2); p32(rate); p32(rate * 4); p16(4); p16(16);
    fwrite("data", 1, 4, f); p32(frames * 4);
    fwrite(g_capbuf.data(), 2, g_capbuf.size(), f);
    fclose(f);
}

}

static struct AudGuard { ~AudGuard() { aud_shutdown(); } } g_aud_guard;   // join the worker before the statics go away at exit
