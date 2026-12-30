// The <script> list of an MV game's index.html, in page order. Used by the
// Vita boot and the PC tool, so both run the same scripts.
#pragma once
#include <algorithm>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

struct MvPageScripts {
    std::vector<std::string> before;   // up to js/main.js; "\x01<n>" names inline[n]
    std::vector<std::string> after;    // behind js/main.js
    std::vector<std::string> inlineBodies;
};

// js/plugins.js and js/main.js are left out: the caller runs them itself.
inline MvPageScripts mvPageScripts(const std::string &html) {
    MvPageScripts out;
    std::vector<std::string> &mvScripts = out.before, &mvPostMainScripts = out.after,
                             &mvInline = out.inlineBodies;
    if (!html.empty()) {
        // Strip HTML comments before scanning <script src="...">.
        std::string clean;
        clean.reserve(html.size());
        for (size_t i = 0; i < html.size(); ) {
            if (i + 3 < html.size() && html.compare(i, 4, "<!--") == 0) {
                size_t end = html.find("-->", i + 4);
                i = (end == std::string::npos) ? html.size() : (end + 3);
            } else {
                clean.push_back(html[i++]);
            }
        }
        bool seenMain = false;
        size_t pos = 0;
        while ((pos = clean.find("<script", pos)) != std::string::npos) {
            size_t tagEnd = clean.find('>', pos);
            if (tagEnd == std::string::npos) break;
            std::string tag = clean.substr(pos, tagEnd - pos);
            pos = tagEnd + 1;
            size_t srcPos = tag.find("src=");
            if (srcPos == std::string::npos) {
                // An inline <script> block (e.g. Your Turn To Die sets
                // $dataFolder there): run it in page order, like a browser.
                size_t bodyEnd = clean.find("</script", pos);
                if (bodyEnd == std::string::npos) break;
                std::string body = clean.substr(pos, bodyEnd - pos);
                pos = bodyEnd;
                const size_t typePos = tag.find("type=");
                if (typePos != std::string::npos &&
                    tag.find("javascript", typePos) == std::string::npos)
                    continue;
                if (body.find_first_not_of(" \t\r\n") == std::string::npos) continue;
                std::string tok = std::string(1, '\x01') + std::to_string(mvInline.size());
                if (seenMain) mvPostMainScripts.push_back(std::move(tok));
                else mvScripts.push_back(std::move(tok));
                mvInline.push_back(std::move(body));
                continue;
            }
            size_t q = srcPos + 4;
            while (q < tag.size() && (tag[q] == ' ' || tag[q] == '\t')) ++q;
            if (q >= tag.size() || (tag[q] != '"' && tag[q] != '\'')) continue;
            char quote = tag[q++];
            size_t qEnd = tag.find(quote, q);
            if (qEnd == std::string::npos) continue;
            std::string src = tag.substr(q, qEnd - q);
            // Ignore external remote URLs.
            if (src.rfind("http://", 0) == 0 || src.rfind("https://", 0) == 0 ||
                src.rfind("//", 0) == 0)
                continue;
            while (src.rfind("./", 0) == 0) src.erase(0, 2);
            while (!src.empty() && src[0] == '/') src.erase(0, 1);
            if (src.empty()) continue;
            if (src == "js/main.js") {
                seenMain = true;
                continue;
            }
            if (src == "js/plugins.js") continue;
            if (seenMain) mvPostMainScripts.push_back(src);
            else mvScripts.push_back(src);
        }
    }
    size_t mvSrcCount = 0;
    for (const std::string &s : mvScripts)
        if (s.empty() || s[0] != '\x01') ++mvSrcCount;
    if (mvSrcCount == 0) {
        mvScripts.erase(std::remove_if(mvScripts.begin(), mvScripts.end(),
                                       [](const std::string &s) { return !s.empty() && s[0] != '\x01'; }),
                        mvScripts.end());
        mvScripts.insert(mvScripts.end(), {
            "js/libs/pixi.js",
            "js/libs/pixi-tilemap.js",
            "js/libs/pixi-picture.js",
            "js/libs/fpsmeter.js",
            "js/libs/lz-string.js",
            "js/libs/iphone-inline-video.browser.js",
            "js/rpg_core.js",
            "js/rpg_managers.js",
            "js/rpg_objects.js",
            "js/rpg_scenes.js",
            "js/rpg_sprites.js",
            "js/rpg_windows.js",
        });
    }
    return out;
}
