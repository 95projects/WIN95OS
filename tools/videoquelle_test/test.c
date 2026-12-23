/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "videoquelle.h"
#include "werbeblocker.h"
static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)
int main(void) {
    char id[16];
    CHECK(vq_youtube_id("https://www.youtube.com/watch?v=dQw4w9WgXcQ", id, 16) && !strcmp(id, "dQw4w9WgXcQ"));
    CHECK(vq_youtube_id("https://www.youtube.com/watch?list=PL1&v=dQw4w9WgXcQ&t=5", id, 16) && !strcmp(id, "dQw4w9WgXcQ"));
    CHECK(vq_youtube_id("https://youtu.be/dQw4w9WgXcQ?t=3", id, 16) && !strcmp(id, "dQw4w9WgXcQ"));
    CHECK(vq_youtube_id("https://m.youtube.com/shorts/abcDEF_-123", id, 16) && !strcmp(id, "abcDEF_-123"));
    CHECK(vq_youtube_id("https://www.youtube-nocookie.com/embed/dQw4w9WgXcQ", id, 16));
    CHECK(!vq_youtube_id("https://www.youtube.com/", id, 16));
    CHECK(!vq_youtube_id("https://example.com/watch?v=dQw4w9WgXcQ", id, 16));
    CHECK(!vq_youtube_id("https://www.youtube.com/watch?v=kurz", id, 16));

    CHECK(vq_ist_mediendatei("http://a.de/x/v.MP4?token=1"));
    CHECK(vq_ist_mediendatei("http://a.de/v.webm"));
    CHECK(!vq_ist_mediendatei("http://a.de/v.mp4.html"));
    CHECK(!vq_ist_mediendatei("http://a.de/video"));

    char o[600];
    vq_url_aufloesen("https://a.de/x/y.html?q=1", "v.mp4", o, 600); CHECK(!strcmp(o, "https://a.de/x/v.mp4"));
    vq_url_aufloesen("https://a.de/x/y.html", "/v/v.mp4", o, 600); CHECK(!strcmp(o, "https://a.de/v/v.mp4"));
    vq_url_aufloesen("https://a.de/x/y.html", "//cdn.b.de/v.mp4", o, 600); CHECK(!strcmp(o, "https://cdn.b.de/v.mp4"));
    vq_url_aufloesen("https://a.de/x/y.html", "http://c.de/v.mp4", o, 600); CHECK(!strcmp(o, "http://c.de/v.mp4"));
    vq_url_aufloesen("https://a.de", "v.mp4", o, 600); CHECK(!strcmp(o, "https://a.de/v.mp4"));

    static const char* J1 =
     "{\"responseContext\":{\"x\":[1,2,{\"a\":\"b\\\"c\"}]},\"playabilityStatus\":{\"status\":\"OK\"},"
     "\"streamingData\":{\"expiresInSeconds\":\"21540\",\"formats\":["
       "{\"itag\":18,\"url\":\"https://rr1.googlevideo.com/videoplayback?a=1\\u0026b=2\",\"mimeType\":\"video/mp4; codecs=\\\"avc1.42001E, mp4a.40.2\\\"\",\"width\":640,\"height\":360},"
       "{\"itag\":22,\"url\":\"https://rr1.googlevideo.com/videoplayback?a=22\\u0026b=2\",\"mimeType\":\"video/mp4; codecs=\\\"avc1.64001F, mp4a.40.2\\\"\",\"width\":1280,\"height\":720},"
       "{\"itag\":43,\"url\":\"https://x/vp8\",\"mimeType\":\"video/webm; codecs=\\\"vp8, vorbis\\\"\",\"height\":1080},"
       "{\"itag\":99,\"signatureCipher\":\"s=abc\",\"mimeType\":\"video/mp4; codecs=\\\"avc1.64001F, mp4a.40.2\\\"\",\"height\":1080}],"
     "\"adaptiveFormats\":[{\"itag\":137,\"url\":\"https://x/v\",\"mimeType\":\"video/mp4; codecs=\\\"avc1.640028\\\"\",\"height\":1080}]},"
     "\"videoDetails\":{\"videoId\":\"dQw4w9WgXcQ\",\"title\":\"K\\u00fchle Musik \\ud83c\\udfb5 & mehr\",\"lengthSeconds\":\"212\",\"author\":\"Kanal\"},"
     "\"adPlacements\":[{\"x\":1}]}";
    struct vq_ergebnis *e = calloc(1, sizeof *e); char f[300];
    int r = vq_json_streams(J1, (unsigned)strlen(J1), e, f, 300);
    CHECK(r == 0);
    CHECK(!strcmp(e->url, "https://rr1.googlevideo.com/videoplayback?a=22&b=2"));
    CHECK(e->hoehe == 720 && e->dauer_s == 212);
    CHECK(!strcmp(e->titel, "K\xc3\xbchle Musik \xf0\x9f\x8e\xb5 & mehr"));
    CHECK(!strcmp(e->kanal, "Kanal"));
    CHECK(!strcmp(e->format, "MP4 (H.264/AAC)"));

    static const char* J2 = "{\"playabilityStatus\":{\"status\":\"LOGIN_REQUIRED\",\"reason\":\"Melde dich an, um zu best\\u00e4tigen\"}}";
    r = vq_json_streams(J2, (unsigned)strlen(J2), e, f, 300); CHECK(r == 1 && strstr(f, "LOGIN_REQUIRED") && strstr(f, "best\xc3\xa4tigen"));
    static const char* J3 = "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"adaptiveFormats\":[{\"itag\":137,\"url\":\"u\"}],\"hlsManifestUrl\":\"https://m/x.m3u8\"}}";
    r = vq_json_streams(J3, (unsigned)strlen(J3), e, f, 300); CHECK(r == 1 && strstr(f, "DASH") && strstr(f, "HLS"));
    static const char* J4 = "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"formats\":[{\"itag\":18,\"signatureCipher\":\"s=1\",\"mimeType\":\"video/mp4; codecs=\\\"avc1.42001E, mp4a.40.2\\\"\"}]}}";
    r = vq_json_streams(J4, (unsigned)strlen(J4), e, f, 300); CHECK(r == 1 && strstr(f, "verschluesselt"));
    static const char* J5 = "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"formats\":[{\"itag\":36,\"url\":\"https://w/v.webm\",\"mimeType\":\"video/webm; codecs=\\\"vp9, opus\\\"\",\"height\":480}]}}";
    r = vq_json_streams(J5, (unsigned)strlen(J5), e, f, 300); CHECK(r == 0 && !strcmp(e->format, "WebM (VP9/Opus)"));
    r = vq_json_streams("<html>", 6, e, f, 300); CHECK(r == 1);
    r = vq_json_streams("{\"playabilityStatus\":{\"status\":\"OK\"", 36, e, f, 300); CHECK(r == 1);   /* abgeschnitten: kein Absturz */

    static const char* H1 = "<html><head><title>Seite</title><meta property=\"og:title\" content=\"Mein &amp; Video\"><meta property=\"og:video\" content=\"/media/clip.mp4?a=1&amp;b=2\"></head></html>";
    CHECK(vq_html_video(H1, (unsigned)strlen(H1), "https://s.de/p/q.html", e) && !strcmp(e->url, "https://s.de/media/clip.mp4?a=1&b=2") && !strcmp(e->titel, "Mein & Video"));
    static const char* H2 = "<body><video width=3 controls><source src=\"v/a.webm\" type=\"video/webm\"></video>";
    CHECK(vq_html_video(H2, (unsigned)strlen(H2), "https://s.de/p/q.html", e) && !strcmp(e->url, "https://s.de/p/v/a.webm"));
    static const char* H3 = "<script type=\"application/ld+json\">{\"@type\":\"VideoObject\",\"contentUrl\":\"https:\\/\\/cdn.s.de\\/x.mp4\"}</script>";
    CHECK(vq_html_video(H3, (unsigned)strlen(H3), "https://s.de/", e) && !strcmp(e->url, "https://cdn.s.de/x.mp4"));
    static const char* H4 = "<video src=\"https://s.de/live.m3u8\"></video><meta property=\"og:video\" content=\"https://s.de/embed/123\">";
    CHECK(!vq_html_video(H4, (unsigned)strlen(H4), "https://s.de/", e));

    static char out[8000];
    strcpy(e->titel, "<b>Tit\"el</b>"); strcpy(e->url, "https://x/v.mp4"); strcpy(e->quelle, "YouTube"); e->dauer_s = 65; e->hoehe = 360; strcpy(e->format, "MP4");
    unsigned l = vq_seite_html(e, "https://www.youtube.com/watch?v=a\"b", 0, out, sizeof out);
    CHECK(l == strlen(out) && strstr(out, "&lt;b&gt;Tit&quot;el") && strstr(out, "player:strom") && strstr(out, "1:05") && !strstr(out, "<b>Tit"));
    CHECK(strstr(out, "v=a&quot;b"));
    l = vq_seite_html(e, "https://x", "Fehler <1>", out, sizeof out);
    CHECK(strstr(out, "Fehler &lt;1&gt;") && !strstr(out, "player:strom"));
    l = vq_seite_html(e, "https://x", 0, out, 200); CHECK(l < 200);   /* kleiner Puffer: abgeschnitten, nicht ueberschrieben */

    /* Werbeblocker */
    wb_setzen(1);
    CHECK(wb_blockiert("https://securepubads.g.doubleclick.net/gpt/pubads_impl.js"));
    CHECK(wb_blockiert("https://pagead2.googlesyndication.com/pagead/js/adsbygoogle.js"));
    CHECK(wb_blockiert("https://www.youtube.com/pagead/adview?ai=1"));
    CHECK(wb_blockiert("https://www.youtube.com/api/stats/ads?x=1"));
    CHECK(!wb_blockiert("https://www.youtube.com/watch?v=dQw4w9WgXcQ"));
    CHECK(!wb_blockiert("https://rr1---sn-abc.googlevideo.com/videoplayback?x=1"));
    CHECK(!wb_blockiert("https://notdoubleclick.net/"));
    CHECK(wb_blockiert("HTTPS://X.CRITEO.COM/a"));
    wb_setzen(0); CHECK(!wb_blockiert("https://doubleclick.net/")); CHECK(wb_css()[0] == 0); wb_setzen(1); CHECK(wb_css()[0] != 0);

    char* y = strdup("{\"playerResponse\":{\"adPlacements\":[{\"a\":1}], \"playerAds\" : [1],\"text\":\"adPlacements\",\"adSlots\":[],\"other\":\"x\"}}");
    size_t yl = strlen(y);
    wb_zaehler_null();
    int t = wb_antwort_filtern("https://www.youtube.com/youtubei/v1/player", y, (unsigned)yl);
    CHECK(t == 3 && strlen(y) == yl && wb_anzahl() == 3);
    CHECK(!strstr(y, "\"adPlacements\":") && !strstr(y, "\"playerAds\"") && !strstr(y, "\"adSlots\"") && strstr(y, "\"axPlacements\":") && strstr(y, "\"text\":\"adPlacements\""));
    char* z = strdup("{\"adPlacements\":[]}");
    CHECK(wb_antwort_filtern("https://example.com/api", z, (unsigned)strlen(z)) == 0 && strstr(z, "\"adPlacements\""));
    wb_setzen(0); CHECK(wb_antwort_filtern("https://www.youtube.com/a", strdup("{\"adSlots\":1}"), 13) == 0);
    printf(fails ? "FEHLER: %d\n" : "ALLE TESTS OK\n", fails);
    return fails != 0;
}
