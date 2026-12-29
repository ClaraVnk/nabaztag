/* The relay's page (main/page.c) written to files on the host, in every
 * state worth a look, for test/page-shots.sh to photograph: the page is
 * seen before a C3 serves it.
 *   page_dump OUTDIR
 */
#include <stdio.h>
#include <string.h>

#include "../main/page.h"

static void to_file(void *ctx, const char *t) { fputs(t, ctx); }

static void dump(const char *dir, const char *name, bool fr, const page_view_t *v, int note)
{
    char path[300];
    snprintf(path, sizeof path, "%s/%s-%s.html", dir, name, fr ? "fr" : "en");
    FILE *f = fopen(path, "w");
    if (!f) { perror(path); return; }
    if (note >= 0) page_note(to_file, f, fr, note);
    else page_main(to_file, f, fr, v);
    fclose(f);
}

int main(int argc, char **argv)
{
    static const char log_ok[] =
        "+0 ms  start: looking for a rabbit in setup mode (belly blinking blue), 120 s\n"
        "+1620 ms  find: cell nabaztagEF on channel 11, rabbit ..beef, -41 dBm, after 1 round\n"
        "+1640 ms  hello: the rabbit answered a probe in 20 ms (try 1): it hears the relay\n"
        "+2280 ms  http: GET /: answered and closed, 1990 bytes in 640 ms, 0 resent\n"
        "+2280 ms  page: Nabaztag 1.4b; server p.nabaztag.com:80, network \"\", DHCP\n"
        "+4100 ms  read back: server terrier.example.com:80, network \"terrier-ab12\", open, DHCP: as written\n"
        "+4500 ms  start: the setup cell is gone after 1000 ms: the rabbit restarted\n"
        "+4500 ms  end: done. 31 frames sent (0 refused by the radio), 29 received (0 repeats, 0 twice, 0 bad sums), 0 TCP resends\n";
    static const char log_no[] =
        "+0 ms  start: looking for a rabbit in setup mode (belly blinking blue), 120 s\n"
        "+120010 ms  find: no Nabaztag cell in 120 s (0 ad hoc beacons heard, none a rabbit's; 0 channel changes refused)\n"
        "+120010 ms  end: no rabbit in setup mode found. 0 frames sent (0 refused by the radio), 0 received (0 repeats, 0 twice, 0 bad sums), 0 TCP resends\n";
    const char *dir = argc > 1 ? argv[1] : ".";
    page_view_t first = { "0.3.0", "terrier-ab12", "", "terrier.example.com", false, 0, false, false, { 0 }, 8, 0, 0, "", false, true };
    page_view_t ready = { "0.3.0", "terrier-ab12", "Box de la maison", "terrier.example.com", true, 1, false, false, { 0 }, 8, 0, 0, "", false, true };
    page_view_t running = ready, done = ready, failed = ready;
    running.run = 1;
    running.log = "+0 ms  start: looking for a rabbit in setup mode (belly blinking blue), 120 s\n";
    done.run = 2; done.end = 0; done.log = log_ok; done.bound = done.here = true;
    done.rabbit[4] = 0xbe; done.rabbit[5] = 0xef;
    failed.run = 2; failed.end = 1; failed.log = log_no;
    /* The option: the cell on WPA2 for a Nabaztag:tag, its rabbit come. */
    page_view_t v2 = ready;
    v2.cell_wpa2 = true; v2.bound = v2.here = true;
    v2.rabbit[4] = 0xca; v2.rabbit[5] = 0xfe;
    for (int fr = 0; fr < 2; fr++) {
        dump(dir, "1-first", fr, &first, -1);
        dump(dir, "2-ready", fr, &ready, -1);
        dump(dir, "3-running", fr, &running, -1);
        dump(dir, "4-done", fr, &done, -1);
        dump(dir, "5-failed", fr, &failed, -1);
        dump(dir, "6-note-joining", fr, NULL, PAGE_SAVED_JOINING);
        dump(dir, "7-note-rabbit", fr, NULL, PAGE_RABBIT_STARTED);
        dump(dir, "8-v2-wpa2", fr, &v2, -1);
        dump(dir, "9-note-bad-key", fr, NULL, PAGE_BAD_KEY);
    }
    return 0;
}
