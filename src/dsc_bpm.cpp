#include "dsc_bpm.h"
#include "song_metadata.h"
#include <Windows.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <tuple>
#include <unordered_map>

namespace diva {
namespace {
constexpr const char* kDscBpmCacheFile = "dsc_bpm_cache.tsv";
constexpr int kDscBpmCacheVersion = 1;
constexpr size_t kMaxDscBytes = 16u * 1024u * 1024u;
constexpr size_t kMaxCacheBytes = 16u * 1024u * 1024u;
constexpr std::uint32_t kSignatureFloor = 0x10000000u;
constexpr std::uint32_t kNewLayoutSignature = 0x10101514u;
constexpr std::uint32_t kFSignature = 0x12020220u;
constexpr std::uint32_t kF2InnerSignature = 0x13120420u;
constexpr std::uint32_t kPvscMagic = 0x43535650u; // "PVSC"

constexpr int kOpEnd = 0;
constexpr int kOpTime = 1;
constexpr int kOpTarget = 6;
constexpr int kOpBarTimeSet = 28;
constexpr int kOpTargetFlyingTime = 58;
constexpr int kOpPvBranchMode = 65;

// Future Tone / Mega Mix+ 107 条 DSC 指令参数个数表：{旧布局长度, 新布局长度}。
// 来源：ReDIVA（MIT License, Copyright (c) 2024 korenkonder）src/KKdLib/dsc.cpp dsc_ac_func[]。
constexpr std::uint8_t kFtOpcodeParamCount[107][2] = {
    {0,0}, {1,1}, {3,4}, {1,2}, {1,2}, {1,2}, {7,7}, {3,4},
    {1,2}, {5,6}, {2,2}, {1,1}, {6,6}, {2,2}, {1,1}, {1,1},
    {3,3}, {2,2}, {2,3}, {3,5}, {4,5}, {3,4}, {3,4}, {4,5},
    {1,2}, {0,0}, {1,2}, {2,4}, {2,2}, {1,2}, {2,1}, {19,21},
    {0,0}, {2,3}, {2,2}, {5,5}, {1,1}, {1,1}, {7,7}, {1,1},
    {1,1}, {2,2}, {1,1}, {2,2}, {1,1}, {2,2}, {3,3}, {3,3},
    {1,1}, {2,2}, {1,2}, {3,3}, {6,6}, {6,6}, {1,1}, {1,1},
    {2,2}, {3,3}, {1,1}, {2,2}, {2,2}, {4,4}, {4,4}, {1,1},
    {2,2}, {1,1}, {2,2}, {1,1}, {1,1}, {3,3}, {3,3}, {3,3},
    {2,2}, {1,1}, {9,9}, {3,3}, {2,2}, {4,4}, {2,2}, {3,3},
    {2,2}, {24,24}, {1,1}, {2,2}, {1,1}, {3,3}, {1,1}, {3,3},
    {4,4}, {1,1}, {2,2}, {6,6}, {3,3}, {2,2}, {3,3}, {3,3},
    {4,4}, {1,1}, {1,1}, {3,3}, {3,3}, {4,4}, {1,1}, {3,3},
    {3,3}, {8,8}, {2,2}
};

// Project DIVA F（0x12020220）84 条指令参数个数表，来源 ReDIVA dsc_f_func[]。
constexpr std::uint8_t kFOpcodeParamCount[84] = {
    0,1,4,2,2,2,11,4,2,6,2,1,6,2,1,1,3,2,3,5,5,4,4,5,2,0,2,4,2,2,1,21,
    0,3,2,5,1,1,7,1,1,2,1,2,1,2,3,3,1,2,2,3,6,6,1,1,2,3,1,2,2,4,4,1,
    2,1,2,1,1,3,3,3,2,1,9,3,2,4,2,3,2,24,1,2
};

// Project DIVA F2nd（PVSC + 0x13120420）111 条指令参数个数表，来源 ReDIVA dsc_f2_func[]。
constexpr std::uint8_t kF2OpcodeParamCount[111] = {
    0,1,4,2,2,2,12,4,2,6,2,1,6,2,2,1,3,2,3,5,5,4,4,5,2,0,2,4,2,2,1,21,
    0,3,2,5,1,1,7,1,1,2,1,2,1,2,3,3,1,2,2,3,6,6,1,1,2,3,1,2,2,4,4,1,
    2,1,2,1,1,3,3,3,2,1,9,3,2,4,2,3,2,22,1,2,1,6,1,9,2,3,3,11,3,2,3,3,
    4,1,1,3,3,4,1,112,1,1,7,2,2,2,5
};

// Project DIVA X（PVSC + 0x13120420）155 条指令参数个数表，来源 ReDIVA dsc_x_func[]。
constexpr std::uint8_t kXOpcodeParamCount[155] = {
    0,1,4,2,2,2,12,4,2,6,2,1,6,2,2,1,3,2,3,5,5,4,4,5,2,0,2,4,2,2,1,21,
    0,3,2,5,1,1,7,1,1,2,1,2,1,2,3,3,1,2,2,3,6,6,1,1,2,3,1,2,2,4,4,1,
    2,1,2,1,1,3,3,3,2,1,2,2,2,2,2,2,3,2,2,2,1,1,1,0,2,3,3,11,3,2,3,3,
    4,1,1,3,3,4,1,112,1,1,7,2,2,2,5,2,3,3,2,2,2,2,2,2,2,3,5,3,3,2,3,2,
    2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,5,9,9,5,3,7,7,6,9,5,5,2
};

inline std::uint32_t SwapU32(std::uint32_t v) {
    return ((v & 0x000000FFu) << 24)
         | ((v & 0x0000FF00u) << 8)
         | ((v & 0x00FF0000u) >> 8)
         | ((v & 0xFF000000u) >> 24);
}

// 参数 bpm 为原始浮点 BPM；消除整数毫秒量化抖动，优先输出整数或 .5 精度文本。
std::string FormatExtractedBpm(double bpm) {
    if (!std::isfinite(bpm) || bpm <= 0.0) return {};
    const double nearestInt = std::round(bpm);
    if (std::abs(bpm - nearestInt) <= 0.25) {
        return std::to_string(static_cast<int>(nearestInt));
    }
    const double nearestHalf = std::round(bpm * 2.0) / 2.0;
    if (std::abs(bpm - nearestHalf) <= 0.12) {
        if (std::floor(nearestHalf) == nearestHalf) {
            return std::to_string(static_cast<int>(nearestHalf));
        }
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "%.1f", nearestHalf);
        return std::string(buf);
    }
    return std::to_string(static_cast<int>(nearestInt));
}

// 参数 hitTimesMs 为非连滑音符命中时刻（毫秒）；在无流速指令时用相邻间隔众数兜底估算 BPM。
BpmValue EstimateBpmFromNoteIntervals(std::vector<double>& hitTimesMs) {
    if (hitTimesMs.size() < 20) return {};
    std::sort(hitTimesMs.begin(), hitTimesMs.end());
    std::vector<double> dedup;
    dedup.reserve(hitTimesMs.size());
    for (double h : hitTimesMs) {
        if (dedup.empty() || h - dedup.back() >= 5.0) dedup.push_back(h);
    }
    if (dedup.size() < 20) return {};

    std::vector<double> iois;
    iois.reserve(dedup.size());
    for (size_t i = 1; i < dedup.size(); ++i) {
        const double d = dedup[i] - dedup[i - 1];
        if (d >= 25.0 && d <= 2000.0) iois.push_back(d);
    }
    if (iois.size() < 15) return {};

    std::unordered_map<int, int> bins;
    int bestBin = 0;
    int bestCount = 0;
    for (double d : iois) {
        const int bin = static_cast<int>(std::lround(d / 3.0)) * 3;
        const int cnt = ++bins[bin];
        if (cnt > bestCount) {
            bestCount = cnt;
            bestBin = bin;
        }
    }
    if (bestBin <= 0 || bestCount <= 0) return {};

    double sum = 0.0;
    int nearCount = 0;
    for (double d : iois) {
        if (std::abs(d - static_cast<double>(bestBin)) <= 6.0) {
            sum += d;
            ++nearCount;
        }
    }
    if (nearCount == 0) return {};
    const double modeMs = sum / static_cast<double>(nearCount);
    if (modeMs <= 0.0) return {};

    double bpm = 30000.0 / modeMs;
    while (bpm < 100.0) bpm *= 2.0;
    while (bpm > 210.0) bpm /= 2.0;
    return ParseBpmValue(FormatExtractedBpm(bpm));
}

// 参数 path 为文件路径；生成统一的缓存键（规范化小写 UTF-8 路径，去除换行和制表符）。
std::string NormalizeCacheKey(const std::filesystem::path& path) {
    std::error_code ec;
    auto normalized = fs::weakly_canonical(path, ec);
    if (ec) normalized = path.lexically_normal();
    std::wstring w = normalized.wstring();
    for (wchar_t& ch : w) {
        if (ch == L'/') ch = L'\\';
        else if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
    }
    std::string key = Utf8(w);
    key.erase(std::remove_if(key.begin(), key.end(),
        [](unsigned char c) { return c == '\t' || c == '\r' || c == '\n'; }), key.end());
    return key;
}

// 参数 value 为待格式化单行字段；移除控制字符防止破坏 TSV 缓存结构。
std::string SanitizeTsvField(std::string value) {
    value.erase(std::remove_if(value.begin(), value.end(),
        [](unsigned char c) { return c == '\t' || c == '\r' || c == '\n'; }), value.end());
    return value;
}

// 参数 song/style/diff 为歌曲与谱面坐标；判断该谱面是否需要从磁盘 .dsc 提取 BPM。
bool NeedsDscBpm(const Song& song, int style, int diff) {
    if (style < 0 || style >= 3 || diff < 0 || diff >= 5) return false;
    if (!song.charts[static_cast<size_t>(style)][static_cast<size_t>(diff)].available) return false;
    // 用户在根目录 song_metadata.toml 中显式覆盖的难度始终最高优先，无需扫描。
    if (song.metadata.userBpmOverride[static_cast<size_t>(diff)] && song.metadata.bpm[static_cast<size_t>(diff)].available) {
        return false;
    }
    // 街机风格下已由内置官谱表 data/song_metadata.toml 覆盖的难度，避免被视觉补丁 Mod 的 .dsc 覆盖口径。
    if (style == 0 && song.metadata.bpm[static_cast<size_t>(diff)].available) {
        return false;
    }
    return true;
}
} // namespace

BpmValue ExtractDscBpmFromMemory(const void* data, size_t size) {
    if (!data || size < 4 || size > kMaxDscBytes) return {};
    const auto* bytes = static_cast<const char*>(data);
    auto readU32Raw = [&](size_t byteOffset) {
        std::uint32_t v = 0;
        std::memcpy(&v, bytes + byteOffset, 4);
        return v;
    };

    struct Bucket {
        size_t count = 0;
        double sumBpm = 0.0;
    };
    struct ParsedStream {
        std::map<int, Bucket> buckets;
        size_t totalNoteEvents = 0;
        std::vector<double> hitTimesMs;
        bool parseError = false;
    };

    auto parseStream = [&](size_t baseOffset, size_t byteLen, bool bigEndian,
                           auto&& getParamCount, int maxOp, bool consolePerNoteFlying) -> ParsedStream {
        ParsedStream res;
        const size_t words = byteLen / 4;
        auto readI32 = [&](size_t wordIdx) -> std::int32_t {
            std::uint32_t v = readU32Raw(baseOffset + wordIdx * 4);
            if (bigEndian) v = SwapU32(v);
            return static_cast<std::int32_t>(v);
        };

        enum class SpeedSource { None, BarTimeSet, TargetFlyingTime };
        SpeedSource speedSource = SpeedSource::None;
        int curBarBpm = 0;
        double curFlyingMs = 1000.0;
        std::int64_t curTime10us = 0;
        int branch = 0;
        bool hasLastSpawn = false;
        std::int64_t lastSpawn10us = 0;

        size_t i = 0;
        while (i < words) {
            const std::int32_t op = readI32(i);
            if (op == kOpEnd) break;
            if (op < 0 || op >= maxOp) {
                res.parseError = true;
                break;
            }
            const int paramCount = getParamCount(op);
            if (i + 1 + static_cast<size_t>(paramCount) > words) {
                res.parseError = true;
                break;
            }

            if (op == kOpTime && paramCount >= 1) {
                curTime10us = static_cast<std::int64_t>(readI32(i + 1));
            } else if (op == kOpPvBranchMode && paramCount >= 1) {
                const int b = readI32(i + 1);
                if (b >= 0 && b <= 2) branch = b;
            } else if (op == kOpBarTimeSet && paramCount >= 2) {
                const int bpm = readI32(i + 1);
                const int ts = readI32(i + 2) + 1;
                if (bpm > 0 && ts > 0) {
                    curBarBpm = bpm;
                    curFlyingMs = (60000.0 * static_cast<double>(ts)) / static_cast<double>(bpm);
                    speedSource = SpeedSource::BarTimeSet;
                }
            } else if (op == kOpTargetFlyingTime && paramCount >= 1) {
                const int ms = readI32(i + 1);
                if (ms > 0) {
                    curFlyingMs = static_cast<double>(ms);
                    curBarBpm = 0;
                    speedSource = SpeedSource::TargetFlyingTime;
                }
            } else if (op == kOpTarget && paramCount >= 7) {
                if (branch != 1) {
                    const int targetType = readI32(i + 1);
                    int noteFlyingMs = 0;
                    if (consolePerNoteFlying && paramCount >= 11) {
                        const int rawFt = readI32(i + 10);
                        if (rawFt > 0 && rawFt <= 20000) noteFlyingMs = rawFt;
                    }
                    const double effectiveFlyingMs = noteFlyingMs > 0 ? static_cast<double>(noteFlyingMs) : curFlyingMs;
                    if (targetType != 15 && targetType != 16) {
                        res.hitTimesMs.push_back(static_cast<double>(curTime10us) * 0.01 + effectiveFlyingMs);
                    }
                    if (!hasLastSpawn || curTime10us != lastSpawn10us) {
                        hasLastSpawn = true;
                        lastSpawn10us = curTime10us;
                        double effBpm = 0.0;
                        if (noteFlyingMs > 0) {
                            effBpm = 240000.0 / static_cast<double>(noteFlyingMs);
                        } else if (speedSource == SpeedSource::BarTimeSet && curBarBpm > 0) {
                            effBpm = static_cast<double>(curBarBpm);
                        } else if (speedSource == SpeedSource::TargetFlyingTime && curFlyingMs > 0.0) {
                            effBpm = 240000.0 / curFlyingMs;
                        }
                        if (effBpm >= 20.0 && effBpm <= 1000.0) {
                            const int bucketKey = static_cast<int>(std::lround(effBpm * 2.0));
                            auto& slot = res.buckets[bucketKey];
                            ++slot.count;
                            slot.sumBpm += effBpm;
                            ++res.totalNoteEvents;
                        }
                    }
                }
            }
            i += 1 + static_cast<size_t>(paramCount);
        }
        return res;
    };

    ParsedStream parsed;
    const std::uint32_t magic = readU32Raw(0);
    if (magic == kPvscMagic && size >= 0x28u) {
        // F2nd / X PVSC 容器：跳过容器头（偏移 8 处为头字节数）+ 内部签名（0x13120420）+ 4 字节 ID。
        const std::uint32_t hdrSize = readU32Raw(8);
        if (hdrSize < 0x20u || static_cast<size_t>(hdrSize) + 8u > size) return {};
        const std::uint32_t innerSig = readU32Raw(hdrSize);
        bool bigEndian = false;
        if (innerSig == kF2InnerSignature) {
            bigEndian = false;
        } else if (SwapU32(innerSig) == kF2InnerSignature) {
            bigEndian = true;
        } else {
            return {};
        }
        const size_t streamOff = static_cast<size_t>(hdrSize) + 8u;
        const size_t streamLen = size - streamOff;
        parsed = parseStream(streamOff, streamLen, bigEndian,
            [](int op) { return static_cast<int>(kF2OpcodeParamCount[op]); }, 111, true);
        if (parsed.parseError) {
            auto xParsed = parseStream(streamOff, streamLen, bigEndian,
                [](int op) { return static_cast<int>(kXOpcodeParamCount[op]); }, 155, true);
            if (!xParsed.parseError || xParsed.totalNoteEvents > parsed.totalNoteEvents) {
                parsed = std::move(xParsed);
            }
        }
    } else if (magic == kFSignature) {
        // Project DIVA F / New Classics 主机脚本格式（0x12020220，TARGET 为 11 参数）。
        parsed = parseStream(4u, size - 4u, false,
            [](int op) { return static_cast<int>(kFOpcodeParamCount[op]); }, 84, true);
    } else {
        // Future Tone / Arcade / Mega Mix+ 街机脚本格式（107 条指令）。
        size_t streamOff = 0;
        bool newLayout = false;
        if (magic >= kSignatureFloor) {
            newLayout = magic >= kNewLayoutSignature;
            streamOff = 4u;
        }
        parsed = parseStream(streamOff, size - streamOff, false,
            [newLayout](int op) { return static_cast<int>(kFtOpcodeParamCount[op][newLayout ? 1 : 0]); }, 107, false);
    }

    if (parsed.parseError && parsed.totalNoteEvents == 0 && parsed.hitTimesMs.empty()) return {};

    if (parsed.totalNoteEvents > 0 && !parsed.buckets.empty()) {
        struct Entry {
            size_t count = 0;
            double avgBpm = 0.0;
        };
        std::vector<Entry> allEntries;
        allEntries.reserve(parsed.buckets.size());
        for (const auto& [key, b] : parsed.buckets) {
            (void)key;
            if (b.count == 0) continue;
            allEntries.push_back({b.count, b.sumBpm / static_cast<double>(b.count)});
        }
        if (allEntries.empty()) return {};

        std::vector<Entry> kept;
        kept.reserve(allEntries.size());
        for (const auto& e : allEntries) {
            const double ratio = static_cast<double>(e.count) / static_cast<double>(parsed.totalNoteEvents);
            if (!(e.count <= 2 && ratio < 0.01)) {
                kept.push_back(e);
            }
        }
        if (kept.empty()) kept = allEntries;

        double minBpm = kept.front().avgBpm;
        double maxBpm = kept.front().avgBpm;
        for (const auto& e : kept) {
            if (e.avgBpm < minBpm) minBpm = e.avgBpm;
            if (e.avgBpm > maxBpm) maxBpm = e.avgBpm;
        }

        const std::string minText = FormatExtractedBpm(minBpm);
        const std::string maxText = FormatExtractedBpm(maxBpm);
        if (minText.empty() || maxText.empty()) return {};
        if (std::abs(maxBpm - minBpm) <= 1.2 || minText == maxText) {
            return ParseBpmValue(minText);
        }
        return ParseBpmValue(minText + "~" + maxText);
    }

    return EstimateBpmFromNoteIntervals(parsed.hitTimesMs);
}

BpmValue ExtractDscBpmFromFile(const std::filesystem::path& path) {
    std::error_code ec;
    const auto sz = fs::file_size(path, ec);
    if (ec || sz < 4 || sz > kMaxDscBytes) return {};
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::vector<char> buf(static_cast<size_t>(sz));
    in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
    if (!in && in.gcount() < 4) return {};
    return ExtractDscBpmFromMemory(buf.data(), static_cast<size_t>(in.gcount()));
}

std::map<std::string, DscBpmCacheEntry> LoadDscBpmCache(const std::filesystem::path& path) {
    std::map<std::string, DscBpmCacheEntry> out;
    std::error_code ec;
    const auto sz = fs::file_size(path, ec);
    if (ec || sz == 0 || sz > kMaxCacheBytes) return out;

    std::ifstream in(path, std::ios::binary);
    if (!in) return out;

    std::string line;
    bool versionMatched = false;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        if (!versionMatched) {
            if (line == ("version=" + std::to_string(kDscBpmCacheVersion))) {
                versionMatched = true;
                continue;
            }
            return {};
        }
        const size_t t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        const size_t t2 = line.find('\t', t1 + 1);
        if (t2 == std::string::npos) continue;
        const size_t t3 = line.find('\t', t2 + 1);
        if (t3 == std::string::npos) continue;
        try {
            DscBpmCacheEntry entry;
            entry.fileSize = std::stoull(line.substr(0, t1));
            entry.mtimeTicks = std::stoll(line.substr(t1 + 1, t2 - t1 - 1));
            entry.bpmText = line.substr(t2 + 1, t3 - t2 - 1);
            std::string key = line.substr(t3 + 1);
            if (!key.empty()) out.insert_or_assign(std::move(key), std::move(entry));
        } catch (...) {
            continue;
        }
    }
    return versionMatched ? out : std::map<std::string, DscBpmCacheEntry>{};
}

bool SaveDscBpmCache(const std::filesystem::path& path, const std::map<std::string, DscBpmCacheEntry>& entries) {
    auto temp = path;
    temp += L".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out << "# DivaInGameSearch DSC BPM cache (auto-generated). Safe to delete to rebuild.\n";
        out << "version=" << kDscBpmCacheVersion << "\n";
        for (const auto& [key, entry] : entries) {
            const std::string cleanKey = SanitizeTsvField(key);
            if (cleanKey.empty()) continue;
            out << entry.fileSize << '\t'
                << entry.mtimeTicks << '\t'
                << SanitizeTsvField(entry.bpmText) << '\t'
                << cleanKey << '\n';
        }
        if (!out.good()) return false;
    }
    return MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

DscBpmScanStats ApplyDscBpmAutoExtraction(
    std::map<int, Song>& songs,
    const std::map<std::tuple<int, int, int>, std::filesystem::path>& chartFiles,
    const std::filesystem::path& home,
    Catalog& out) {
    const auto start = std::chrono::steady_clock::now();
    DscBpmScanStats stats;
    const auto cachePath = home / kDscBpmCacheFile;
    auto cache = home.empty() ? std::map<std::string, DscBpmCacheEntry>{} : LoadDscBpmCache(cachePath);
    bool dirty = false;

    // 按唯一物理文件去重扫描，避免同一 .dsc 被多处引用时重复 IO 与重复计算。
    std::map<std::string, BpmValue> resolvedByKey;
    std::set<std::string> referencedKeys;

    for (const auto& [coord, filePath] : chartFiles) {
        const auto [songId, style, diff] = coord;
        const auto songIt = songs.find(songId);
        if (songIt == songs.end()) continue;
        if (!NeedsDscBpm(songIt->second, style, diff)) continue;

        const std::string key = NormalizeCacheKey(filePath);
        if (key.empty()) continue;
        referencedKeys.insert(key);

        auto memIt = resolvedByKey.find(key);
        if (memIt == resolvedByKey.end()) {
            std::error_code ecSize, ecTime;
            const auto sz = fs::file_size(filePath, ecSize);
            const auto mt = fs::last_write_time(filePath, ecTime);
            if (ecSize || ecTime) continue;
            const std::uint64_t fileSize = static_cast<std::uint64_t>(sz);
            const std::int64_t mtimeTicks = static_cast<std::int64_t>(mt.time_since_epoch().count());

            BpmValue value;
            const auto cachedIt = cache.find(key);
            if (cachedIt != cache.end()
                && cachedIt->second.fileSize == fileSize
                && cachedIt->second.mtimeTicks == mtimeTicks) {
                ++stats.cacheHits;
                if (!cachedIt->second.bpmText.empty()) {
                    value = ParseBpmValue(cachedIt->second.bpmText);
                }
            } else {
                ++stats.parsedFiles;
                value = ExtractDscBpmFromFile(filePath);
                cache[key] = DscBpmCacheEntry{fileSize, mtimeTicks, value.available ? value.text : ""};
                dirty = true;
            }
            memIt = resolvedByKey.emplace(key, std::move(value)).first;
        }

        if (memIt->second.available) {
            songIt->second.charts[static_cast<size_t>(style)][static_cast<size_t>(diff)].dscBpm = memIt->second;
            ++stats.appliedCharts;
        }
    }

    // 清理已卸载或不再引用的过期缓存条目，保持缓存文件精简。
    for (auto it = cache.begin(); it != cache.end();) {
        if (!referencedKeys.contains(it->first)) {
            it = cache.erase(it);
            ++stats.prunedEntries;
            dirty = true;
        } else {
            ++it;
        }
    }

    if (dirty && !home.empty()) {
        stats.cacheSaved = SaveDscBpmCache(cachePath, cache);
        if (!stats.cacheSaved) {
            out.diagnostics.push_back("无法写入 DSC BPM 缓存文件 dsc_bpm_cache.tsv。");
        }
    }

    stats.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    if (stats.cacheHits > 0 || stats.parsedFiles > 0) {
        out.diagnostics.push_back(
            "DSC BPM 自动提取：命中缓存 " + std::to_string(stats.cacheHits)
            + " 份，新扫描 " + std::to_string(stats.parsedFiles)
            + " 份，生效谱面 " + std::to_string(stats.appliedCharts)
            + " 份（" + std::to_string(static_cast<int>(std::lround(stats.milliseconds))) + " ms）。");
    }
    return stats;
}
}
