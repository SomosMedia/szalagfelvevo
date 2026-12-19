/* emcap probe: checks the Elgato Video Capture and grabs a short raw sample.
 * usage: emcap_probe [seconds] [composite|svideo] [outdir]
 * writes outdir/probe.yuv (YUYV 720x576, up to 75 frames) and outdir/probe.pcm (s16le 48k stereo)
 */
#include "emcap.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>

static FILE *fv, *fa;
static int saved;

static void lg(void *ctx, const char *m) { (void)ctx; printf("[emcap] %s\n", m); fflush(stdout); }
static void on_frame(void *ctx, const uint8_t *f, uint64_t n)
{
    (void)ctx; (void)n;
    if (fv && saved < 75) { fwrite(f, 1, EMCAP_FRAME_BYTES, fv); saved++; }
}
static void on_audio(void *ctx, const int16_t *pcm, int frames)
{
    (void)ctx;
    if (fa) fwrite(pcm, 4, (size_t)frames, fa);
}

int main(int argc, char **argv)
{
    int secs = argc > 1 ? atoi(argv[1]) : 6;
    int input = (argc > 2 && !strcmp(argv[2], "svideo")) ? 1 : 0;
    const char *dir = argc > 3 ? argv[3] : ".";
    char err[256], path[1024];

    emcap_t *c = emcap_open(lg, NULL, err, sizeof err);
    if (!c) { printf("HIBA: %s\n", err); return 1; }
    emcap_dump_descriptors(c);
    const char *db = getenv("EMCAP_DUMP_BEFORE"), *da = getenv("EMCAP_DUMP_AFTER");
    if (db) { printf("dump before init -> %s: %d\n", db, emcap_dump_regs(c, db)); }
    if (getenv("EMCAP_NOINIT")) {
        printf("NOINIT: using the device as the previous program left it\n");
        if (emcap_attach_noinit(c, 1) < 0) { printf("HIBA: attach failed\n"); emcap_close(c); return 2; }
    } else if (emcap_init(c, input, 1) < 0) { printf("HIBA: init failed\n"); emcap_close(c); return 2; }
    if (da) { printf("dump after init -> %s: %d\n", da, emcap_dump_regs(c, da)); }
    if (getenv("EMCAP_DUMP_ONLY")) { emcap_close(c); return 0; }

    snprintf(path, sizeof path, "%s/probe.yuv", dir); fv = fopen(path, "wb");
    snprintf(path, sizeof path, "%s/probe.pcm", dir); fa = fopen(path, "wb");
    if (emcap_start(c, on_frame, on_audio, NULL) < 0) { printf("HIBA: start failed\n"); emcap_close(c); return 3; }

    for (int s = 1; s <= secs; s++) {
        sleep(1);
        emcap_stats_t st; emcap_get_stats(c, &st);
        int raw; int lock = emcap_signal_locked(c, &raw);
        printf("t=%ds frames=%llu fields=%llu short=%llu isoerr=%llu audio=%llu (%.0f Hz) lock=%d (0x%02x)\n",
               s, (unsigned long long)st.frames, (unsigned long long)st.fields,
               (unsigned long long)st.short_fields, (unsigned long long)st.iso_errors,
               (unsigned long long)st.audio_frames, (double)st.audio_frames / s, lock, raw & 0xff);
        fflush(stdout);
    }
    emcap_stop(c);
    if (fv) fclose(fv);
    if (fa) fclose(fa);
    printf("saved %d frames\n", saved);
    emcap_close(c);
    return 0;
}
