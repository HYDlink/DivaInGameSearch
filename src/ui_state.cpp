#include "ui_state.h"
#include <Windows.h>
#include <algorithm>
#include <fstream>
#include <sstream>

namespace diva {
namespace {
// 参数 text 为原始配置值；去除首尾空白。
std::string Trim(std::string_view text) {
    size_t start = 0;
    while (start < text.size() && (text[start] == ' ' || text[start] == '\t' || text[start] == '\r' || text[start] == '\n')) ++start;
    size_t end = text.size();
    while (end > start && (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r' || text[end - 1] == '\n')) --end;
    return std::string(text.substr(start, end - start));
}
} // namespace

const char* SongSortColumnName(SongSortColumn col) {
    switch (col) {
        case SongSortColumn::Name: return "name";
        case SongSortColumn::ReleaseDate: return "release_date";
        case SongSortColumn::Bpm: return "bpm";
        case SongSortColumn::Easy: return "easy";
        case SongSortColumn::Normal: return "normal";
        case SongSortColumn::Hard: return "hard";
        case SongSortColumn::Extreme: return "extreme";
        case SongSortColumn::ExExtreme: return "ex_extreme";
        case SongSortColumn::Pvid: return "pvid";
        case SongSortColumn::Default:
        default: return "default";
    }
}

SongSortColumn ParseSongSortColumn(std::string_view text) {
    const std::string s = Trim(text);
    if (s == "name") return SongSortColumn::Name;
    if (s == "release_date") return SongSortColumn::ReleaseDate;
    if (s == "bpm") return SongSortColumn::Bpm;
    if (s == "easy") return SongSortColumn::Easy;
    if (s == "normal") return SongSortColumn::Normal;
    if (s == "hard") return SongSortColumn::Hard;
    if (s == "extreme") return SongSortColumn::Extreme;
    if (s == "ex_extreme") return SongSortColumn::ExExtreme;
    if (s == "pvid") return SongSortColumn::Pvid;
    return SongSortColumn::Default;
}

const char* SortDirectionName(SortDirection dir) {
    switch (dir) {
        case SortDirection::Ascending: return "asc";
        case SortDirection::Descending: return "desc";
        case SortDirection::None:
        default: return "none";
    }
}

SortDirection ParseSortDirection(std::string_view text) {
    const std::string s = Trim(text);
    if (s == "asc") return SortDirection::Ascending;
    if (s == "desc") return SortDirection::Descending;
    return SortDirection::None;
}

UiState LoadUiState(const std::filesystem::path& path) {
    UiState state;
    std::ifstream in(path, std::ios::binary);
    if (!in) return state;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = Trim(std::string_view(line).substr(0, eq));
        const std::string value = Trim(std::string_view(line).substr(eq + 1));
        if (key == "song_sort_column") {
            state.songSortColumn = ParseSongSortColumn(value);
        } else if (key == "song_sort_direction") {
            state.songSortDirection = ParseSortDirection(value);
        } else if (key == "song_filter_pack") {
            state.songFilterPack = value;
        } else if (key == "song_filter_difficulty") {
            try {
                const int d = std::stoi(value);
                state.songFilterDifficulty = (d >= 0 && d <= 4) ? d : -1;
            } catch (...) {
                state.songFilterDifficulty = -1;
            }
        }
    }
    if (state.songSortColumn == SongSortColumn::Default || state.songSortDirection == SortDirection::None) {
        state.songSortColumn = SongSortColumn::Default;
        state.songSortDirection = SortDirection::None;
    }
    return state;
}

bool SaveUiState(const std::filesystem::path& path, const UiState& state) {
    const SongSortColumn col = (state.songSortDirection == SortDirection::None) ? SongSortColumn::Default : state.songSortColumn;
    const SortDirection dir = (col == SongSortColumn::Default) ? SortDirection::None : state.songSortDirection;
    const int diff = (state.songFilterDifficulty >= 0 && state.songFilterDifficulty <= 4) ? state.songFilterDifficulty : -1;
    std::string sanitizedPack = state.songFilterPack;
    sanitizedPack.erase(std::remove_if(sanitizedPack.begin(), sanitizedPack.end(),
        [](unsigned char c) { return c == '\r' || c == '\n'; }), sanitizedPack.end());

    auto temp = path;
    temp += L".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out << "# Auto-saved UI state for DIVA In-Game Search. Safe to delete to reset.\n";
        out << "song_sort_column=" << SongSortColumnName(col) << "\n";
        out << "song_sort_direction=" << SortDirectionName(dir) << "\n";
        out << "song_filter_pack=" << sanitizedPack << "\n";
        out << "song_filter_difficulty=" << diff << "\n";
        if (!out.good()) return false;
    }
    return MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}
}
