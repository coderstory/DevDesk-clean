// debt246：ConPTY v2 redist 三级查找顺序判定（terminal_conpty_lookup.h 纯函数）。
// 覆盖：env 优先于 exe 旁、env 空白/引号清洗、exe 旁路径尾部斜杠规整、双缺=空串
// （空串=调用方回落系统 inbox CreatePseudoConsole 的契约）。头无平台依赖，全平台编译。
#include "doctest.h"

#include "platform/terminal/terminal_conpty_lookup.h"


using platform::terminal::conptyDirCandidate;

// 一张覆盖表：每行 = 原用例的 (env, exeDir) → 期望目录，行的分组语义见行注释。
// 行序即原用例顺序，断言行与拆分前一一对应。
REGISTER_TEST(conptyLookupTable,
              "ConPTY 目录查找：env 优先/清洗/回落/尾斜杠/双缺", {
    struct Case {
        const wchar_t* env;
        const wchar_t* exeDir;
        const wchar_t* expect;
    };
    const Case cases[] = {
        // env 非空恒优先，原样透传
        {L"D:/libs/conpty", L"C:\\app", L"D:/libs/conpty"},
        {L"relative\\dir", L"C:\\app", L"relative\\dir"},
        // env 空白/引号清洗后非空仍优先
        {L"  D:\\libs\\conpty  ", L"C:\\app", L"D:\\libs\\conpty"},
        {L"\"D:\\libs\\conpty\"", L"C:\\app", L"D:\\libs\\conpty"},
        // env 全空白视同未设，落 exe 旁 conpty
        {L"   ", L"C:\\app", L"C:\\app\\conpty"},
        {L"\"\"", L"C:\\app", L"C:\\app\\conpty"},
        {L"", L"C:\\app", L"C:\\app\\conpty"},
        // exe 旁路径尾部斜杠规整
        {L"", L"C:\\app\\", L"C:\\app\\conpty"},
        {L"", L"C:\\app\\\\", L"C:\\app\\conpty"},
        {L"", L"/opt/app/", L"/opt/app\\conpty"},
        // 双缺 = 空串（契约：调用方回落 inbox CreatePseudoConsole）
        {L"", L"", L""},
        {L"  ", L"", L""},
        {L"", L"  ", L""},
        {L"", L"\"", L""},
    };
    for (const Case& c : cases) {
        DOCTEST_CHECK(conptyDirCandidate(c.env, c.exeDir) == std::wstring(c.expect));
    }
    return true;
});