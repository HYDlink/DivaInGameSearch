#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace diva {
namespace fs=std::filesystem;

// 用户文本表（服装名称表、曲目别名表）共用的安全上限。
inline constexpr size_t kUserTableMaxBytes=8*1024*1024;
inline constexpr size_t kUserTableMaxValueBytes=1024;

// 参数 text 为UTF-8参照信息；将控制字符改为空格，确保注释内容不能注入新的配置行。
std::string SanitizeTableComment(std::string text);

// 参数 path 为用户或参照文件；以有界方式读取原始字节，文件缺失、过大或读取失败返回空状态。
std::optional<std::string> ReadUserTableText(const fs::path& path);

// 参数 text 为原始UTF-8字节；检查是否为合法UTF-8编码。
bool ValidateUserTableUtf8(std::string_view text);

// 参数 text 为用户填写的值；空白、超长或包含控制字符时返回false。
bool ValidUserTableValue(const std::string& text);

// 参数 text/maxId 为编号文本与允许上限；仅接受非负十进制整数，拒绝前导零、符号、溢出和尾随字符。
std::optional<int> ParseUserTableId(std::string_view text,int maxId);

// 参数 home 为插件目录；userFile/referenceFile 为用户表与自动参照表文件名；
// userHeader/referenceHeader 为各自文件头说明；rows 为生成的键值对行；diagnostics 为诊断列表；
// label 为用于诊断提示的中文名称。用户表仅在不存在时创建，自动参照表按需通过临时文件原子替换。
void SyncUserTableFiles(const fs::path& home,const char* userFile,const char* referenceFile,
    std::string_view userHeader,std::string_view referenceHeader,const std::string& rows,
    std::vector<std::string>& diagnostics,const char* label);
}
