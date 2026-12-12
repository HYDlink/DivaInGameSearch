#pragma once
#include "core.h"
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace diva {
// 单条磁盘 .dsc BPM 缓存项：按文件大小与最后修改时间戳判断增量失效。
struct DscBpmCacheEntry {
    std::uint64_t fileSize = 0;
    std::int64_t mtimeTicks = 0;
    std::string bpmText;
};

// 单次增量扫描的统计汇总，用于诊断日志。
struct DscBpmScanStats {
    size_t cacheHits = 0;
    size_t parsedFiles = 0;
    size_t appliedCharts = 0;
    size_t prunedEntries = 0;
    bool cacheSaved = false;
    double milliseconds = 0.0;
};

// 参数 data/size 为 .dsc 文件二进制内容与字节数；提取有效谱面流速 BPM（无流速指令时降级为 Note 间隔估算）。
BpmValue ExtractDscBpmFromMemory(const void* data, size_t size);

// 参数 path 为磁盘 .dsc 文件路径；读取并提取有效 BPM，失败或无有效音符返回不可用 BpmValue。
BpmValue ExtractDscBpmFromFile(const std::filesystem::path& path);

// 参数 path 为缓存文件（dsc_bpm_cache.tsv）路径；读取已缓存的 .dsc BPM 映射，版本不匹配或损坏返回空表。
std::map<std::string, DscBpmCacheEntry> LoadDscBpmCache(const std::filesystem::path& path);

// 参数 path/entries 为缓存路径与完整缓存映射；原子替换落盘。
bool SaveDscBpmCache(const std::filesystem::path& path, const std::map<std::string, DscBpmCacheEntry>& entries);

// 参数 songs/chartFiles/home/out 为曲目表、按 (pvid, style, diff) 索引的磁盘 .dsc 物理路径、插件目录与目录快照；
// 按文件大小与修改时间增量扫描缺失或变更的 .dsc，填充 Chart::dscBpm 并按需原子更新 dsc_bpm_cache.tsv。
DscBpmScanStats ApplyDscBpmAutoExtraction(
    std::map<int, Song>& songs,
    const std::map<std::tuple<int, int, int>, std::filesystem::path>& chartFiles,
    const std::filesystem::path& home,
    Catalog& out);
}
