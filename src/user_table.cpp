#include "user_table.h"
#include <Windows.h>
#include <atomic>
#include <charconv>
#include <fstream>

namespace diva {
namespace {
std::atomic<uint64_t> referenceSequence{0};

// 参数 path/text 为目标文件与UTF-8内容；仅在文件不存在时创建，永不覆盖已有文件。
bool CreateTextExclusive(const fs::path& path,const std::string& text) {
    if(text.size()>kUserTableMaxBytes) return false;
    const HANDLE file=CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE) return false;
    DWORD written=0;
    const bool okay=WriteFile(file,text.data(),static_cast<DWORD>(text.size()),&written,nullptr) && written==text.size();
    CloseHandle(file);
    if(!okay) DeleteFileW(path.c_str());
    return okay;
}
}

std::string SanitizeTableComment(std::string text) {
    for(auto& ch:text) if(static_cast<unsigned char>(ch)<0x20 || ch==0x7f) ch=' ';
    return text;
}

std::optional<std::string> ReadUserTableText(const fs::path& path) {
    std::ifstream input(path,std::ios::binary|std::ios::ate);
    const auto size=input.tellg();
    if(size<0 || size>static_cast<std::streamoff>(kUserTableMaxBytes)) return {};
    std::string text(static_cast<size_t>(size),'\0');
    input.seekg(0);
    if(size && !input.read(text.data(),size)) return {};
    return text;
}

bool ValidateUserTableUtf8(std::string_view text) {
    if(text.empty()) return true;
    return MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),static_cast<int>(text.size()),nullptr,0)!=0;
}

bool ValidUserTableValue(const std::string& text) {
    if(text.size()>kUserTableMaxValueBytes || text.find_first_not_of(' ')==std::string::npos) return false;
    for(const auto ch:text) if(static_cast<unsigned char>(ch)<0x20 || ch==0x7f) return false;
    return true;
}

std::optional<int> ParseUserTableId(std::string_view text,int maxId) {
    if(text.empty() || (text.size()>1 && text.front()=='0')) return {};
    int id=-1;
    const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),id);
    if(error!=std::errc() || end!=text.data()+text.size() || id<0 || id>maxId) return {};
    return id;
}

void SyncUserTableFiles(const fs::path& home,const char* userFile,const char* referenceFile,
    std::string_view userHeader,std::string_view referenceHeader,const std::string& rows,
    std::vector<std::string>& diagnostics,const char* label) {
    if(rows.empty()) return;
    std::error_code error;
    fs::create_directories(home,error);
    if(error) {diagnostics.push_back(std::string("无法创建")+label+"目录；已有搜索目录仍可使用。");return;}
    const auto userPath=home/userFile;
    if(!fs::exists(userPath,error) && !CreateTextExclusive(userPath,"\xEF\xBB\xBF"+std::string(userHeader)+rows))
        diagnostics.push_back(std::string("未能创建自定义")+label+"："+userFile+"。");
    const auto referencePath=home/referenceFile;
    const auto reference="\xEF\xBB\xBF"+std::string(referenceHeader)+rows;
    if(const auto previous=ReadUserTableText(referencePath);previous && *previous==reference) return;
    auto temporary=referencePath;
    temporary+=L".tmp-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(++referenceSequence);
    if(!CreateTextExclusive(temporary,reference)) {
        diagnostics.push_back(std::string("未能更新自动")+label+"参照表；用户文件保持原样。");
        return;
    }
    if(!MoveFileExW(temporary.c_str(),referencePath.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporary.c_str());
        diagnostics.push_back(std::string("自动")+label+"参照表替换失败；用户文件保持原样。");
    }
}
}
