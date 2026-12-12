#pragma once

// ===========================================================================
// text_util.hpp —— UTF-8 / UTF-16 互转 + 命令行切分
// ===========================================================================
//
// 约定：**程序内部一律 UTF-8**（std::string），只在真正调 Win32 API 的那一行
// 才转成 UTF-16。理由：命令行、脚本文件、路径、文本内容只有一种表示，
// 编码 bug 就少一半。
//
// Windows 的坑：narrow 字符串的路径（std::ifstream("中文.txt")）会按系统代码页
// （中文机器是 GBK）解释，UTF-8 的字节会被当 GBK 解码 → 找不到文件。
// 所以凡是碰文件系统的地方，都用这里转成 wide 再传。
// ===========================================================================

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <string>
#include <vector>

namespace mf {

inline std::string toUtf8(const std::wstring& w) {
    if (w.empty()) return std::string();
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr,
                                        0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string s(static_cast<std::size_t>(n), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr,
                          nullptr);
    return s;
}

inline std::wstring toWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr,
                                        0);
    if (n <= 0) return std::wstring();
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

inline std::string trim(const std::string& s) {
    std::size_t b = 0;
    std::size_t e = s.size();
    while (b < e && static_cast<unsigned char>(s[b]) <= ' ') ++b;
    while (e > b && static_cast<unsigned char>(s[e - 1]) <= ' ') --e;
    return s.substr(b, e - b);
}

inline std::string lowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

inline bool endsWithNoCase(const std::string& s, const std::string& suffix) {
    if (s.size() < suffix.size()) return false;
    const std::string tail = s.substr(s.size() - suffix.size());
    return lowerAscii(tail) == lowerAscii(suffix);
}

// 是不是场景文件（两种方言都算）：`.mfscene` = 简单方言，`.xmfscene` = 允许加载期展开的扩展方言。
inline bool isScenePath(const std::string& s) {
    return endsWithNoCase(s, ".mfscene") || endsWithNoCase(s, ".xmfscene");
}

// 扩展名**看着像**场景、但不是（例如把 `mfscene` 写成 `mfsence`）。
// 存在的意义只有一条：别让人把"把 mfscene 拼错"读成"这个软件不认识我的文件"。
// 只认 `.mfs…` / `.xmfs…` 开头，`notes.txt`、`a.mfscene` 都不算。
inline bool looksLikeTypoedScene(const std::string& s) {
    const std::size_t dot = s.find_last_of('.');
    if (dot == std::string::npos) return false;
    const std::string ext = lowerAscii(s.substr(dot));
    if (ext == ".mfscene" || ext == ".xmfscene") return false;
    return ext.rfind(".mfs", 0) == 0 || ext.rfind(".xmfs", 0) == 0;
}

// 按空白切分，支持双引号包住的参数：-o "my file.png"
inline std::vector<std::string> splitCommandLine(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    bool inQuote = false;
    bool hasToken = false;

    for (const char ch : line) {
        if (ch == '"') {
            inQuote = !inQuote;
            hasToken = true;
            continue;
        }
        if (!inQuote && static_cast<unsigned char>(ch) <= ' ') {
            if (hasToken) {
                out.push_back(cur);
                cur.clear();
                hasToken = false;
            }
            continue;
        }
        cur.push_back(ch);
        hasToken = true;
    }
    if (hasToken) out.push_back(cur);
    return out;
}

// 记事本 / PowerShell 5.1 的 `Set-Content -Encoding UTF8` 都会写 UTF-8 BOM。
// 读到带 BOM 的第一行会因为前三个字节对不上而认不出 '# 注释'，所以剥掉。
inline void stripUtf8Bom(std::string& s) {
    if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF &&
        static_cast<unsigned char>(s[1]) == 0xBB && static_cast<unsigned char>(s[2]) == 0xBF) {
        s.erase(0, 3);
    }
}

inline bool isExistingFile(const std::string& pathUtf8) {
    const std::wstring w = toWide(pathUtf8);
    if (w.empty()) return false;
    const DWORD attr = ::GetFileAttributesW(w.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return false;
    return (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

inline bool isExistingDir(const std::string& pathUtf8) {
    const std::wstring w = toWide(pathUtf8);
    if (w.empty()) return false;
    const DWORD attr = ::GetFileAttributesW(w.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return false;
    return (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

// 绝对路径判定（只用来区分「拖进来的」和「手敲的」）：
// 拖进 Explorer 的路径总是绝对的，手敲的多半是相对的。
inline bool isAbsolutePath(const std::string& p) {
    if (p.size() >= 2 && p[1] == ':') return true;                   // C:\...
    if (p.size() >= 2 && p[0] == '\\' && p[1] == '\\') return true;  // \\server\share
    return false;
}

// 取路径的所在目录。`C:\a\b.txt` → `C:\a`；`C:\b.txt` → `C:\`；`\a.txt` → `\`。
inline std::string parentDirOf(const std::string& p) {
    const std::size_t cut = p.find_last_of("\\/");
    if (cut == std::string::npos) return std::string();
    if (cut == 0) return p.substr(0, 1);
    if (cut == 2 && p[1] == ':') return p.substr(0, 3);
    return p.substr(0, cut);
}

inline bool setCurrentDir(const std::string& pathUtf8) {
    const std::wstring w = toWide(pathUtf8);
    if (w.empty()) return false;
    return ::SetCurrentDirectoryW(w.c_str()) != 0;
}

// 改完工作目录再取绝对路径：命令行里后续的相对路径才有确定的基准。
inline std::string absolutePathOf(const std::string& pathUtf8) {
    const std::wstring w = toWide(pathUtf8);
    if (w.empty()) return pathUtf8;
    wchar_t buf[MAX_PATH * 2] = {};
    const DWORD n = ::GetFullPathNameW(w.c_str(), static_cast<DWORD>(sizeof(buf) / sizeof(buf[0])),
                                       buf, nullptr);
    if (n == 0 || n >= sizeof(buf) / sizeof(buf[0])) return pathUtf8;
    return toUtf8(std::wstring(buf));
}

}  // namespace mf
