// 终端设置的非 Windows 兜底选项表（macOS 一等公民口径：zsh 默认，设计 §4.2④）。
#include "terminal_settings.h"

#include <dirent.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <vector>

#if defined(__APPLE__)
#include <CoreText/CoreText.h>
#endif

namespace terminal {

namespace {

// 系统等宽族名上限（超出部分截断；首项 "" 不计入）。
constexpr size_t kMaxSystemFontFamilies = 200;

#if defined(__APPLE__)
// ASCII 样本 advance 全等 = 等宽。判据单靠 symbolic trait 不够：CJK 族整字宽会被
// 标成 mono，但拉丁面比例；单靠度量也不够：Nerd Font Propo / Wingdings 之类比例
// 或符号族的样本宽度可能恰好相同。两者同时成立才入表。
bool monospaceByMetrics(CTFontRef font) {
    const UniChar samples[] = {'i', 'W', 'm', '.', '1', 'M'};
    const CFIndex count = static_cast<CFIndex>(sizeof(samples) / sizeof(samples[0]));
    CGGlyph glyphs[sizeof(samples) / sizeof(samples[0])] = {};
    if (CTFontGetGlyphsForCharacters(font, samples, glyphs, count) == false) return false;
    CGFloat width = 0.0;
    for (CFIndex i = 0; i < count; ++i) {
        CGSize advance{0.0, 0.0};
        CTFontGetAdvancesForGlyphs(font, kCTFontOrientationHorizontal, &glyphs[i], &advance, 1);
        if (advance.width <= 0.0) return false;
        if (i == 0) {
            width = advance.width;
        } else if (std::fabs(advance.width - width) > 1e-4) {
            return false;
        }
    }
    return true;
}

bool familyIsMonospace(CFStringRef name) {
    const CTFontDescriptorRef descriptor = CTFontDescriptorCreateWithNameAndSize(name, 12.0);
    if (descriptor == nullptr) return false;
    const CTFontRef font = CTFontCreateWithFontDescriptor(descriptor, 12.0, nullptr);
    CFRelease(descriptor);
    if (font == nullptr) return false;
    bool mono = false;
    // 未知族名会静默替换成系统兜底字体：族名回读不符即不采信。
    const auto resolved =
        static_cast<CFStringRef>(CTFontCopyAttribute(font, kCTFontFamilyNameAttribute));
    if (resolved != nullptr) {
        if (CFStringCompare(resolved, name, kCFCompareCaseInsensitive) == kCFCompareEqualTo) {
            SInt32 symbolic = 0;
            const CFDictionaryRef traits = CTFontCopyTraits(font);
            if (traits != nullptr) {
                const auto number =
                    static_cast<CFNumberRef>(CFDictionaryGetValue(traits, kCTFontSymbolicTrait));
                if (number != nullptr) CFNumberGetValue(number, kCFNumberSInt32Type, &symbolic);
                CFRelease(traits);
            }
            mono = (symbolic & kCTFontMonoSpaceTrait) != 0 && monospaceByMetrics(font);
        }
        CFRelease(resolved);
    }
    CFRelease(font);
    return mono;
}

std::vector<std::string> enumerateMonospaceFamilies() {
    std::vector<std::string> families;
    const CFArrayRef names = CTFontManagerCopyAvailableFontFamilyNames();
    if (names == nullptr) return families;
    const CFIndex count = CFArrayGetCount(names);
    families.reserve(static_cast<size_t>(count));
    for (CFIndex i = 0; i < count; ++i) {
        const auto name = static_cast<CFStringRef>(CFArrayGetValueAtIndex(names, i));
        if (name == nullptr || !familyIsMonospace(name)) continue;
        char buffer[512];
        if (CFStringGetCString(name, buffer, sizeof(buffer), kCFStringEncodingUTF8)) {
            families.emplace_back(buffer);
        }
    }
    CFRelease(names);
    return families;
}
#endif

} // namespace

std::vector<std::string> terminalFontOptionValues() {
    // 静态缓存：sanitize 每次存/读都会查表，mac 全量枚举 ~50ms，不能重复跑。
    static const std::vector<std::string> cached = [] {
        std::vector<std::string> families;
#if defined(__APPLE__)
        families = enumerateMonospaceFamilies();
#endif
        // 枚举不可用（非 macOS / CoreText 失败 / 空表）→ 保留内置 4 项回退。
        if (families.empty()) return std::vector<std::string>{"", "Menlo", "SF Mono", "JetBrains Mono"};
        std::sort(families.begin(), families.end());
        families.erase(std::unique(families.begin(), families.end()), families.end());
        if (families.size() > kMaxSystemFontFamilies) families.resize(kMaxSystemFontFamilies);
        families.insert(families.begin(), "");  // 首项恒 "" = 内置等宽
        return families;
    }();
    return cached;
}

std::vector<std::string> terminalShellOptionValues() {
    // 首项 "" = 平台默认（mac 四段解析链在后端）
    return {"", "bash", "sh"};
}

std::string terminalDefaultShellName() { return "zsh"; }

// need#452：macOS/POSIX 路径大小写敏感（设计 §2.1 平台规则）
bool startupDirPathEqual(const std::string& a, const std::string& b) { return a == b; }

bool canEnterDirectory(const std::string& dir) {
    if (dir.empty()) return false;
    if (access(dir.c_str(), R_OK | X_OK) != 0) return false;
    DIR* d = opendir(dir.c_str());
    if (d == nullptr) return false;
    closedir(d);
    return true;
}

} // namespace terminal
