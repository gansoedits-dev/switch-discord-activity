#include <switch.h>
#include <json-c/json.h>
#include <curl/curl.h>
#include <time.h>
#include <sys/stat.h>
#include <map>
#include <string.h>
#include "music.hpp"
#include "discord.hpp"
#include "logging.hpp"
#include "nowplaying.hpp"
#include "tags.hpp"
#include "config.h"

#define APP_ID_PATH "sdmc:/config/switchrpc_music_app.txt"
#define COVERS_PATH "sdmc:/config/switchrpc_covers"
#define API "https://gaming-sdk.com/api/v9/users/@me/headless-sessions"

static std::string s_token, s_path, s_seen;   // session, track on the card, last poll
static u64 s_postedAt = 0, s_start = 0;
static bool s_ok = false;
static std::string s_rejected;                // app ID Discord wouldn't use

// Discord draws one card per application, so the music needs its own
static std::string musicAppId() {
    char buf[32] = "";
    if (FILE* f = fopen(APP_ID_PATH, "r")) {
        if (fscanf(f, "%20[0-9]", buf) != 1) buf[0] = 0;
        fclose(f);
    }
    return strlen(buf) >= 17 ? buf : "";
}

// Discord wants 2..128 bytes; never split a UTF-8 character
static std::string fit(std::string s) {
    if (s.size() > 128) {
        size_t n = 125;
        while (n && (s[n] & 0xC0) == 0x80) n--;
        s = s.substr(0, n) + "...";
    }
    if (s.size() < 2) s += "  ";
    return s;
}

static void add(json_object* o, const char* k, const std::string& v) {
    json_object_object_add(o, k, json_object_new_string(v.c_str()));
}

const std::string& musicSessionToken() { return s_token; }

void musicStop() {
    if (!s_token.empty() && deleteSessionToken(s_token)) s_token.clear();
    s_path.clear();
    s_ok = false;
}

static bool post(const Tags& t, const std::string& cover, u64 startSec, u32 durSec) {
    const std::string appId = musicAppId();
    json_object *body = json_object_new_object(), *list = json_object_new_array(),
                *a = json_object_new_object(), *ts = json_object_new_object(), *as = json_object_new_object();
    json_object_object_add(a, "type", json_object_new_int(2));   // Listening
    add(a, "flags", "0");
    add(a, "application_id", appId);
    add(a, "platform", "desktop");
    add(a, "name", "sys-tune");
    add(a, "details", fit(t.title));
    if (!t.artist.empty()) add(a, "state", fit(t.artist));
    if (durSec) {                        // progress bar
        add(ts, "start", std::to_string(startSec * 1000));
        add(ts, "end", std::to_string((startSec + durSec) * 1000));
    }
    json_object_object_add(a, "timestamps", ts);
    if (!cover.empty()) add(as, "large_image", cover);
    if (!t.album.empty()) add(as, "large_text", fit(t.album));
    json_object_object_add(a, "assets", as);
    json_object_array_add(list, a);
    json_object_object_add(body, "activities", list);
    if (!s_token.empty()) add(body, "token", s_token);

    std::string response;
    bool ok = false;
    for (int attempt = 0; attempt < 2 && !ok; attempt++) {
        response.clear();
        struct curl_slist* hd = curl_slist_append(NULL, "Content-Type: application/json; charset=utf-8");
        ok = authenticatedRequest(API, "POST", hd, json_object_get_string(body), &response);
        if (ok || response.find("401") == std::string::npos) break;
        writeToLog("[Music] Got 401, logging in again and retrying.");
        discordForceRefresh();
    }
    json_object_put(body);
    writeToLog("[Music] Discord answered (%s): %.600s", ok ? "ok" : "error", response.c_str());
    if (!ok) {
        s_token.clear();
        if (response.find("\"code\"") != std::string::npos && response.find("401") == std::string::npos &&
            response.find("retry_after") == std::string::npos)
            s_rejected = appId;               // fall back to the note on the game
        return false;
    }
    json_object *r = json_tokener_parse(response.c_str()), *tok;
    if (r && json_object_object_get_ex(r, "token", &tok)) {
        if (s_token != json_object_get_string(tok)) {
            s_token = json_object_get_string(tok);
            saveSessionTokenToFile(s_token);
        }
    } else ok = false;
    json_object *list2, *id;
    if (ok && json_object_object_get_ex(r, "activities", &list2) && json_object_array_length(list2) &&
        json_object_object_get_ex(json_object_array_get_idx(list2, 0), "application_id", &id) &&
        appId != json_object_get_string(id)) {
        writeToLog("[Music] Discord replaced the application ID: a second card isn't possible this way.");
        s_rejected = appId;
    }
    json_object_put(r);
    return ok;
}

static std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}

// Apple's public album art search: nothing to upload, and it works where the
// image hosts don't resolve. Only accepted when the artist matches.
static std::string appleCover(const Tags& t) {
    if (t.artist.empty() || t.album.empty()) return "";
    CURL* c = curl_easy_init();
    if (!c) return "";
    std::string term = t.artist + " " + t.album, out, body;
    char* esc = curl_easy_escape(c, term.c_str(), 0);
    std::string url = std::string("https://itunes.apple.com/search?media=music&entity=album&limit=5&term=") + (esc ? esc : "");
    curl_free(esc);
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 15L);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, +[](char* p, size_t s, size_t n, void* u) -> size_t {
        std::string* b = static_cast<std::string*>(u);
        if (b->size() + s * n > 24 * 1024) return 0;      // small heap
        b->append(p, s * n);
        return s * n;
    });
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &body);
    CURLcode res = performWithDnsFallback(c, "itunes.apple.com", &body);
    curl_easy_cleanup(c);
    if (res != CURLE_OK) { writeToLog("[Music] Apple cover search failed: %s", curl_easy_strerror(res)); return ""; }

    json_object *root = json_tokener_parse(body.c_str()), *list, *v;
    if (root && json_object_object_get_ex(root, "results", &list)) {
        for (size_t i = 0; i < json_object_array_length(list) && out.empty(); i++) {
            json_object* r = json_object_array_get_idx(list, i);
            if (!json_object_object_get_ex(r, "artistName", &v) ||
                lower(json_object_get_string(v)).find(lower(t.artist)) == std::string::npos) continue;
            if (json_object_object_get_ex(r, "artworkUrl100", &v)) out = json_object_get_string(v);
        }
    }
    json_object_put(root);
    size_t p = out.find("100x100");
    if (p != std::string::npos) out.replace(p, 7, "512x512");
    writeToLog("[Music] Apple cover: %s", out.empty() ? "not found" : out.c_str());
    return out;
}

// uploaded covers, one per album: "key url" lines on the SD card
static std::string coverUrl(const std::string& path, const Tags& t) {
    static std::map<std::string, bool> failed;
    u64 hash = 1469598103934665603ULL;
    std::string id = t.album.empty() ? path : t.artist + "|" + t.album;
    id += "|" + std::to_string(t.coverLen);

    for (unsigned char c : id) hash = (hash ^ c) * 1099511628211ULL;
    char key[17], k[17], url[256];
    snprintf(key, sizeof(key), "%016llx", (unsigned long long)hash);
    if (FILE* f = fopen(COVERS_PATH, "r")) {
        while (fscanf(f, "%16s %255s", k, url) == 2)
            if (!strcmp(k, key)) { fclose(f); return url; }
        fclose(f);
    }
    std::string out;
    if (failed.count(key)) return "";
    out = appleCover(t);
    FILE* mp3 = out.empty() && t.coverLen ? fopen(path.c_str(), "rb") : nullptr;
    if (!out.empty() || (mp3 && uploadCover(mp3, t.coverOff, t.coverLen, t.png, out))) {
        if (FILE* f = fopen(COVERS_PATH, "a")) { fprintf(f, "%s %s\n", key, out.c_str()); fclose(f); }
    } else failed[key] = true;
    if (mp3) fclose(mp3);
    return out;
}

std::string musicTick(const Settings& cfg, bool online) {
    static std::string inlineSeen, inlineSong;
    SysTune now = cfg.music && cfg.enabled ? sysTune() : SysTune();
    bool stable = now.path == s_seen;    // two polls: skipping songs doesn't spam
    s_seen = now.path;

    std::string name = now.path.substr(now.path.find_last_of('/') + 1);
    size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && dot > 0) name.erase(dot);

    std::string appId = musicAppId();
    if (!cfg.musicCard || appId.empty() || appId == s_rejected) {
        musicStop();
        if (name == inlineSeen) inlineSong = name;
        inlineSeen = name;
        return inlineSong;
    }
    if (!online) return "";
    if (now.path.empty()) { if (!s_token.empty()) musicStop(); s_path.clear(); return ""; }
    if (!stable) return "";

    u64 t = getRawNowSec(), start = (u64)nowSec() - now.pos;
    bool changed = now.path != s_path;
    bool seeked = !changed && (start > s_start + 5 || s_start > start + 5);
    bool due = t - s_postedAt >= (s_ok ? 600 : 30);
    if (!changed && !seeked && !due) return "";

    std::string old;
    if (changed || seeked) {             // new session first, then drop the old: no gap
        old = s_token;
        s_token.clear();
    }
    Tags tags = readTags(now.path.c_str());
    writeToLog("[Music] File %s | title '%s' | artist '%s' | cover %zu bytes", now.path.c_str(),
               tags.title.c_str(), tags.artist.c_str(), tags.coverLen);
    if (tags.title.empty()) tags.title = name;
    std::string cover = cfg.musicCover ? coverUrl(now.path, tags) : "";
    s_ok = post(tags, cover, start, now.dur);
    if (!old.empty()) deleteSessionToken(old);
    s_path = now.path;
    s_start = start;
    s_postedAt = t;
    if (s_ok && changed) writeToLog("[Music] Listening to %s", tags.title.c_str());
    return "";
}
