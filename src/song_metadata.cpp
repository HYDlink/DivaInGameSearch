#include "song_metadata.h"
#include "i18n.h"
#include "user_table.h"
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <toml.hpp>

namespace diva {
namespace {
constexpr const char* kBuiltinMetadataRelPath = "data/song_metadata.toml";
constexpr const char* kUserMetadataFile = "song_metadata.toml";
constexpr int kMaxSongPvid = 9999999;
constexpr std::array<const char*, 5> kDiffBpmKeys = {
    "bpm_easy", "bpm_normal", "bpm_hard", "bpm_extreme", "bpm_ex_extreme"
};

// 参数 text 为待修剪文本；去除首尾 ASCII 空白。
std::string TrimAscii(std::string_view text) {
    size_t start = 0;
    while (start < text.size() && (text[start] == ' ' || text[start] == '\t' || text[start] == '\r' || text[start] == '\n')) ++start;
    size_t end = text.size();
    while (end > start && (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r' || text[end - 1] == '\n')) --end;
    return std::string(text.substr(start, end - start));
}

// 参数 text 为正浮点数文本；严格解析有限正浮点，拒绝尾随非法字符。
bool ParsePositiveFloat(const std::string& text, float& value) {
    if (text.empty()) return false;
    char* end = nullptr;
    const float parsed = std::strtof(text.c_str(), &end);
    if (!end || *end != '\0' || !std::isfinite(parsed) || parsed <= 0.0f) return false;
    value = parsed;
    return true;
}

// 参数 node 为 TOML 节点；把字符串、整数或浮点数统一转为 BPM 文本。
std::optional<std::string> ReadBpmNodeText(const toml::node& node) {
    if (const auto s = node.value<std::string>()) return *s;
    if (const auto i = node.value<int64_t>()) return std::to_string(*i);
    if (const auto f = node.value<double>()) {
        if (!std::isfinite(*f) || *f <= 0.0) return std::nullopt;
        if (std::floor(*f) == *f) return std::to_string(static_cast<int64_t>(*f));
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "%.2f", *f);
        std::string text(buf);
        while (!text.empty() && text.back() == '0') text.pop_back();
        if (!text.empty() && text.back() == '.') text.pop_back();
        return text;
    }
    return std::nullopt;
}

// 参数 meta 为歌曲元信息；检查有效难度之间是否存在不同的 BPM 展示值。
void RefreshBpmVaries(SongMetadata& meta) {
    std::string first;
    meta.bpmVaries = false;
    for (const auto& entry : meta.bpm) {
        if (!entry.available) continue;
        if (first.empty()) first = entry.text;
        else if (entry.text != first) {
            meta.bpmVaries = true;
            return;
        }
    }
}

// 参数 path/header 为目标路径与头注释；仅在文件不存在时原子创建空用户覆盖模板。
void EnsureUserMetadataTemplate(const fs::path& path, std::string_view header, std::vector<std::string>& diagnostics) {
    std::error_code error;
    if (fs::exists(path, error)) return;
    if (error) return;
    auto temp = path;
    temp += L".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out.write(header.data(), static_cast<std::streamsize>(header.size()));
        if (!out.good()) {
            diagnostics.push_back("无法生成曲目元信息覆盖模板 song_metadata.toml。");
            return;
        }
    }
    if (MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == 0) {
        fs::remove(temp, error);
        diagnostics.push_back("无法替换曲目元信息覆盖模板 song_metadata.toml。");
    }
}

// 参数 path/songs/label/diagnostics 为 TOML 文件路径、曲目表、中文来源名与诊断列表；按字段级合并元信息。
size_t MergeMetadataFile(const fs::path& path, std::map<int, Song>& songs, const char* label,
    bool isUserOverride, std::vector<std::string>& diagnostics, size_t& invalidOut) {
    std::error_code error;
    if (!fs::exists(path, error)) return 0;
    const auto text = ReadUserTableText(path);
    if (!text) {
        diagnostics.push_back(std::string(label) + "无法读取或超过8MiB；已忽略。");
        return 0;
    }
    if (!ValidateUserTableUtf8(*text)) {
        diagnostics.push_back(std::string(label) + "不是有效UTF-8；已忽略。");
        return 0;
    }
    toml::table config;
    try {
        config = toml::parse(*text);
    } catch (const std::exception&) {
        diagnostics.push_back(std::string(label) + "TOML语法错误；已忽略，未改写文件。");
        return 0;
    }
    const auto songTable = config["song"].as_table();
    if (!songTable) return 0;

    size_t applied = 0;
    for (const auto& [key, node] : *songTable) {
        const auto id = ParseUserTableId(key.str(), kMaxSongPvid);
        const auto entry = node.as_table();
        if (!id || !entry) {
            ++invalidOut;
            continue;
        }
        const auto found = songs.find(*id);
        if (found == songs.end()) continue;

        auto& meta = found->second.metadata;
        bool touched = false;

        if (const auto rd = (*entry)["release_date"].value<std::string>()) {
            const auto trimmed = TrimAscii(*rd);
            if (!trimmed.empty()) {
                const int parsed = ParseReleaseDate(trimmed);
                if (parsed > 0) {
                    meta.releaseDate = parsed;
                    touched = true;
                } else {
                    ++invalidOut;
                }
            }
        }
        if (const auto exRd = (*entry)["exex_release_date"].value<std::string>()) {
            const auto trimmed = TrimAscii(*exRd);
            if (!trimmed.empty()) {
                const int parsed = ParseReleaseDate(trimmed);
                if (parsed > 0) {
                    meta.exexReleaseDate = parsed;
                    touched = true;
                } else {
                    ++invalidOut;
                }
            }
        }
        if (const auto* bpmNode = entry->get("bpm")) {
            if (const auto bpmText = ReadBpmNodeText(*bpmNode)) {
                const auto trimmed = TrimAscii(*bpmText);
                if (!trimmed.empty()) {
                    const auto parsed = ParseBpmValue(trimmed);
                    if (parsed.available) {
                        for (size_t idx = 0; idx < meta.bpm.size(); ++idx) {
                            meta.bpm[idx] = parsed;
                            if (isUserOverride) meta.userBpmOverride[idx] = true;
                        }
                        touched = true;
                    } else {
                        ++invalidOut;
                    }
                }
            } else {
                ++invalidOut;
            }
        }
        for (size_t d = 0; d < kDiffBpmKeys.size(); ++d) {
            if (const auto* diffNode = entry->get(kDiffBpmKeys[d])) {
                if (const auto bpmText = ReadBpmNodeText(*diffNode)) {
                    const auto trimmed = TrimAscii(*bpmText);
                    if (!trimmed.empty()) {
                        const auto parsed = ParseBpmValue(trimmed);
                        if (parsed.available) {
                            meta.bpm[d] = parsed;
                            if (isUserOverride) meta.userBpmOverride[d] = true;
                            touched = true;
                        } else {
                            ++invalidOut;
                        }
                    }
                } else {
                    ++invalidOut;
                }
            }
        }
        if (const auto note = (*entry)["note"].value<std::string>()) {
            const auto trimmed = TrimAscii(*note);
            if (!trimmed.empty()) {
                meta.note = trimmed;
                touched = true;
            }
        }
        if (touched) {
            RefreshBpmVaries(meta);
            ++applied;
        }
    }
    return applied;
}
} // namespace

int ParseReleaseDate(std::string_view text) {
    const std::string s = TrimAscii(text);
    if (s.size() < 8 || s.size() > 10) return 0;
    int y = 0, m = 0, d = 0;
    char sep1 = 0, sep2 = 0;
    char extra = 0;
    if (std::sscanf(s.c_str(), "%d%c%d%c%d%c", &y, &sep1, &m, &sep2, &d, &extra) != 5) return 0;
    if ((sep1 != '-' && sep1 != '/' && sep1 != '.') || sep1 != sep2) return 0;
    if (y < 1900 || y > 2999 || m < 1 || m > 12 || d < 1 || d > 31) return 0;
    return y * 10000 + m * 100 + d;
}

std::string FormatReleaseDate(int yyyymmdd, std::string_view locale) {
    if (yyyymmdd <= 0) return {};
    const int y = yyyymmdd / 10000;
    const int m = (yyyymmdd / 100) % 100;
    const int d = yyyymmdd % 100;
    if (y < 1900 || y > 2999 || m < 1 || m > 12 || d < 1 || d > 31) return {};
    char buf[16]{};
    if (locale == "zh-CN") {
        std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", y, m, d);
    } else if (locale == "ja") {
        std::snprintf(buf, sizeof(buf), "%04d/%02d/%02d", y, m, d);
    } else {
        std::snprintf(buf, sizeof(buf), "%02d/%02d/%04d", m, d, y);
    }
    return std::string(buf);
}

BpmValue ParseBpmValue(std::string_view text) {
    std::string s = TrimAscii(text);
    if (s.empty() || s == "-" || s == "—" || s == "废弃谱面" || s == "廢棄譜面") return {};
    size_t pos = 0;
    while ((pos = s.find("～", pos)) != std::string::npos) {
        s.replace(pos, 3, "~");
        pos += 1;
    }
    const size_t tilde = s.find('~');
    if (tilde != std::string::npos) {
        const std::string left = TrimAscii(std::string_view(s).substr(0, tilde));
        const std::string right = TrimAscii(std::string_view(s).substr(tilde + 1));
        float lo = 0.0f, hi = 0.0f;
        if (!ParsePositiveFloat(left, lo) || !ParsePositiveFloat(right, hi)) return {};
        if (lo > hi) std::swap(lo, hi);
        return BpmValue{left + "~" + right, lo, hi, true};
    }
    float single = 0.0f;
    if (!ParsePositiveFloat(s, single)) return {};
    return BpmValue{s, single, single, true};
}

const BpmValue& ResolveChartBpm(const Song& song, int style, int difficulty) {
    static const BpmValue kEmpty{};
    if (difficulty < 0 || difficulty >= 5) return kEmpty;
    const int s = std::clamp(style, 0, 2);
    const size_t d = static_cast<size_t>(difficulty);
    // 1. 用户根目录 song_metadata.toml 覆盖始终最高优先级。
    if (song.metadata.userBpmOverride[d] && song.metadata.bpm[d].available) {
        return song.metadata.bpm[d];
    }
    // 2. 街机模式优先使用内置官谱表 data/song_metadata.toml。
    if (s == 0 && song.metadata.bpm[d].available) {
        return song.metadata.bpm[d];
    }
    // 3. Mod 谱面或独立风格谱面使用从磁盘 .dsc 自动提取的流速 BPM。
    const auto& dsc = song.charts[static_cast<size_t>(s)][d].dscBpm;
    if (dsc.available) return dsc;
    // 4. 兜底回退到元信息表。
    if (song.metadata.bpm[d].available) return song.metadata.bpm[d];
    return kEmpty;
}

const BpmValue& ResolveSongBpm(const Song& song, int style, int filterDifficulty, int preferredDifficulty) {
    static const BpmValue kEmpty{};
    const int s = std::clamp(style, 0, 2);
    if (filterDifficulty >= 0 && filterDifficulty < 5) {
        return ResolveChartBpm(song, s, filterDifficulty);
    }
    const auto& styleCharts = song.charts[static_cast<size_t>(s)];
    const bool hasAnyChart = std::any_of(styleCharts.begin(), styleCharts.end(),
        [](const Chart& c) { return c.available; });
    auto eligible = [&](int d) -> const BpmValue* {
        if (d < 0 || d >= 5) return nullptr;
        if (hasAnyChart && !styleCharts[static_cast<size_t>(d)].available) return nullptr;
        const auto& cand = ResolveChartBpm(song, s, d);
        return cand.available ? &cand : nullptr;
    };
    if (const auto* preferred = eligible(preferredDifficulty)) return *preferred;
    static constexpr std::array<int, 5> kPriority = {3, 2, 1, 0, 4};
    for (int d : kPriority) {
        if (const auto* cand = eligible(d)) return *cand;
    }
    for (int d : kPriority) {
        const auto& cand = ResolveChartBpm(song, s, d);
        if (cand.available) return cand;
    }
    return kEmpty;
}

const BpmValue& ResolveSongBpm(const Song& song, int filterDifficulty) {
    return ResolveSongBpm(song, 0, filterDifficulty, -1);
}

bool SongBpmVaries(const Song& song, int style) {
    const int s = std::clamp(style, 0, 2);
    const auto& styleCharts = song.charts[static_cast<size_t>(s)];
    const bool hasAnyChart = std::any_of(styleCharts.begin(), styleCharts.end(),
        [](const Chart& c) { return c.available; });
    std::string first;
    for (int d = 0; d < 5; ++d) {
        if (hasAnyChart && !styleCharts[static_cast<size_t>(d)].available) continue;
        const auto& bpm = ResolveChartBpm(song, s, d);
        if (!bpm.available) continue;
        if (first.empty()) first = bpm.text;
        else if (bpm.text != first) return true;
    }
    return false;
}

void ApplySongMetadata(std::map<int, Song>& songs, const std::filesystem::path& home, Catalog& out) {
    const auto builtinPath = home / kBuiltinMetadataRelPath;
    const auto userPath = home / kUserMetadataFile;
    EnsureUserMetadataTemplate(userPath, Tr(Tx::song_metadata_user_header), out.diagnostics);

    size_t builtinInvalid = 0, userInvalid = 0;
    const size_t builtinCount = MergeMetadataFile(builtinPath, songs, "内置曲目元信息表", false, out.diagnostics, builtinInvalid);
    const size_t userCount = MergeMetadataFile(userPath, songs, "用户曲目元信息表", true, out.diagnostics, userInvalid);
    if (builtinCount > 0 || userCount > 0 || builtinInvalid > 0 || userInvalid > 0) {
        out.diagnostics.push_back("曲目元信息：内置加载 " + std::to_string(builtinCount) + " 首，用户覆盖 "
            + std::to_string(userCount) + " 首，无效项 " + std::to_string(builtinInvalid + userInvalid) + " 个。");
    }
}
}
