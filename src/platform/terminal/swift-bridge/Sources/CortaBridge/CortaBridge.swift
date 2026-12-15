// CortaBridge — DevDesk 自建桥接门面（Phase 0 骨架，Phase 1 直接续用）。
// 职责边界：只做类型翻译与线程编排（技术卡 §5.1），零终端逻辑；解析/网格/回滚/选区文本全留核心。
import AppKit
import CortaPOSIX
import CortaTerminal
import Dispatch
import Foundation

/// 边界 POD：单 cell。C++ 侧镜像同布局 struct（swift_bridge.h）。
/// fg/bg 透传核心 Color.rawValue（kind 位+payload，Phase 1 在 widget 侧映射主题/ANSI）；
/// attrs 透传核心 CellAttributes.rawValue。
public struct BridgeCell {
    public var cp: UInt32 = 0    // 首 Unicode scalar；0=空 cell
    public var fg: UInt32 = 0
    public var bg: UInt32 = 0
    public var attrs: UInt16 = 0
    public var width: UInt8 = 1  // 1=半角 2=宽字（grapheme 占位近似，Phase 1 用 CharacterWidth 精化）
    public init() {}
}

/// 快照元数据。cell 数组内存由调用方（C++）拥有，见 snapshotCells 契约。
public struct BridgeCellMeta {
    public var rows: Int32 = 0
    public var cols: Int32 = 0
    public var cursorRow: Int32 = 0
    public var cursorCol: Int32 = 0
    public init() {}
}

/// 动态默认色读回 POD（bug#667；C++ 侧镜像 TerminalFrame 的 dyn 字段）。
/// fg/bg = 0xRRGGBB（宿主播种后的当前生效值）；overridden=1 表示子进程已用
/// OSC 10/11 改写该侧——渲染据此换默认前景/画布底（「答出的就是画出的」）。
public struct BridgeDynamicColors {
    public var fg: UInt32 = 0
    public var bg: UInt32 = 0
    public var fgOverridden: Int32 = 0
    public var bgOverridden: Int32 = 0
    public init() {}
}

/// 会话状态 POD。
public struct BridgeStatus {
    public var phase: Int32 = 0   // 0=running 1=exited
    public var exitCode: Int32 = 0
    public init() {}
}

/// 内联图片放置 POD（C++ 侧 platform::TerminalImagePlacement 同布局）。
/// row 相对 baseScrollbackTotal；columns/rows=0 = 缺省（按像素尺寸换算）；
/// generation = 该 imageID 的 store 代际（缓存键的一部分）。
public struct BridgeImagePlacement {
    public var imageID: UInt32 = 0
    public var placementID: UInt32 = 0
    public var row: Int32 = 0
    public var column: Int32 = 0
    public var columns: Int32 = 0
    public var rows: Int32 = 0
    public var baseScrollbackTotal: Int64 = 0
    public var zIndex: Int32 = 0
    public var pixelWidth: Int32 = 0
    public var pixelHeight: Int32 = 0
    public var generation: Int64 = 0
    public init() {}
}

/// OSC 133 命令记录 POD（C++ 侧 platform::TerminalCommandRecord 同布局）。
/// 行号 = 文档绝对行（回滚+当前屏同一坐标系，裁旧/reflow 由核重映射）。
/// 三个可选字段用 Int32.min 哨兵：endRow 无值 = 仍在运行；exitStatus 无值 = 无状态。
public struct BridgeCommandRecord {
    public var id: Int32 = 0
    public var promptRow: Int32 = 0
    public var outputStartRow: Int32 = Int32.min
    public var endRow: Int32 = Int32.min
    public var exitStatus: Int32 = Int32.min
    public init() {}
}

/// 可视网格容量上限 640 列 × 240 行 = 153600 cell。
/// bug508 起因：旧上限 200×60=12000 在 4K 外接屏或 12px 小字号下（列数 ≈550）整帧丢弃 → 白屏；
/// 新上限按 640×240 覆盖 6K 屏 + 小字号余量，镜像缓冲常驻增量 ≈3MB（五维预算内）。
/// 溢出契约：rows*cols > cellCapacity 时 snapshotCells 返回 false，不部分拷贝；
/// C++ 侧镜像同值常量（swift_bridge.cpp kCellCapacity），两侧以用例锁定一致。
public enum BridgeLimits {
    public static let maxCols = 640
    public static let maxRows = 240
    public static let cellCapacity = maxCols * maxRows  // 153600
}

/// spawn 错误盒（let 静态实例 = 并发安全持有）。
final class SpawnErrorBox: @unchecked Sendable {
    let lock = NSLock()
    var lastError = ""
}

/// 桥接会话：spawn / write / snapshotCells / scrollback / selectionText / status / setWakeCallback / stop。
/// 线程模型（技术卡 §5.3 三规则+审计 P2-B 第 4 拆除规则）：
/// 1. 核心读线程只触发本类内部 dispatch → 主队列 → trampoline，核心线程永不直接进 C++；
/// 2. snapshotCells/write/resize/stop/status 只在 EUI 主线程调；
/// 3. 唤醒合并：脏标记已置位则不再 enqueue（审计 P3-D 防队列洪水）；
/// 4. stop() 置位后在途 main-queue block 一律静默，不触发 trampoline（悬空 ctx 防护）。
public final class CortaBridgeSession: @unchecked Sendable {
    private let session: TerminalSession
    private let lock = NSLock()
    private var wakeFnPtr: UnsafeMutableRawPointer?
    private var wakeCtx: UnsafeMutableRawPointer?
    private var wakePending = false
    private var stopped = false
    private var phase: Int32 = 0
    private var exitCode: Int32 = 0
    /// bug#667 播种记录（改写判定基准；nil=尚未播种）
    private var seededFg: RGB?
    private var seededBg: RGB?
    /// bug#667：takeFrameState 顺带 take 走的 bell 边沿（takeBell 补发，防丢）
    private var pendingBell = false
    private var generation: Int32 = 0
    /// 回看/选区读取面复用同一唤醒代际的快照：每次读取都 session.snapshot() 要走
    /// 状态锁 + Grid 值拷贝 + waiter 计数，长回滚区逐行搜索时按行放大。generation 只在
    /// onOutput/onChildExit 推进（resize 的 reflow 提交后同样触发 onOutput），
    /// 两代之间网格不可变 —— 同代际复用与重新取内容等价。
    private var cachedGrid: Grid?
    private var cachedGridGeneration: Int32 = -1

    /// 最近一次 spawn 失败原因（let 盒子=并发安全；Swift 6 全局可变态禁令绕行）。
    private static let errorBox = SpawnErrorBox()

    /// spawn 失败原因写出到 UTF-8（容量不足/无记录返回 false）。
    public static func lastSpawnError(
        _ out: UnsafeMutablePointer<UInt8>, capacity: Int32
    ) -> Bool {
        errorBox.lock.lock(); defer { errorBox.lock.unlock() }
        return copyUTF8(errorBox.lastError, to: out, capacity: capacity)
    }

    /// spawn 失败返回 nil（F-07 失败卡消息面：错误经 lastSpawnError 读取）。
    /// workingDirectory：会话启动目录（need328）；nil = 上游默认 cwd 行为。
    /// environment：子进程环境；nil = 上游默认（`ChildEnvironment.default()`，已按
    /// SECURITY §4.3 剥掉终端相关变量）。need513 走 ZDOTDIR overlay 时只多一个键。
    public convenience init?(
        executable: String, arguments: [String] = [], rows: Int32, cols: Int32,
        workingDirectory: String? = nil, environment: [String: String]? = nil
    ) {
        let size = TerminalSize(
            rows: UInt16(max(rows, 1)), columns: UInt16(max(cols, 1)))
        let session: TerminalSession
        do {
            // 与 C++ 侧 kScrollbackDefault（module_terminal/terminal_settings.h）同值。
            // 跨语言无法共享常量，改一处必须同步另一处（Windows vterm 也按 1000 裁）。
            session = try TerminalSession(
                executable: executable, arguments: arguments,
                environment: environment ?? ChildEnvironment.default(), size: size,
                workingDirectory: workingDirectory, scrollbackLimit: 1000)
        } catch {
            CortaBridgeSession.errorBox.lock.lock()
            CortaBridgeSession.errorBox.lastError = "\(error)"
            CortaBridgeSession.errorBox.lock.unlock()
            return nil
        }
        self.init(owned: session)
    }

    /// 选区文本写系统剪贴板（Cmd+C 硬验收 F-04）。
    public static func copyToClipboard(_ bytes: UnsafePointer<UInt8>, count: Int32) -> Bool {
        guard count > 0,
              let text = String(bytes: UnsafeBufferPointer(start: bytes, count: Int(count)),
                                encoding: .utf8)
        else { return false }
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(text, forType: .string)
        return true
    }

    /// 交互 shell 入口（DevDesk 集成用）。核心语义：executable 自身即 argv0，
    /// arguments 只放额外参数（实测传 [executable] 会把二进制当脚本执行 → 127）。
    /// zdotDir（need513）：非 nil 时把子进程 ZDOTDIR 指过去（临时 overlay 目录，
    /// 内含 source 用户 rc 再抹提示符 @hostname 的 .zshrc）。nil = 原样不注入。
    public static func spawnInteractive(
        executable: String, rows: Int32, cols: Int32, workingDirectory: String? = nil,
        zdotDir: String? = nil
    ) -> CortaBridgeSession? {
        guard let zdotDir else {
            return CortaBridgeSession(
                executable: executable, arguments: [], rows: rows, cols: cols,
                workingDirectory: workingDirectory)
        }
        var environment = ChildEnvironment.default()
        environment["ZDOTDIR"] = zdotDir
        return CortaBridgeSession(
            executable: executable, arguments: [], rows: rows, cols: cols,
            workingDirectory: workingDirectory, environment: environment)
    }

    /// C++ 侧便捷口：shell 命令串（zsh -f -c，无交互/无 prompt，测试与 POC 用）。
    /// 与 init?(executable:) 签名同形会撞 C++ 重载，故取独立静态工厂名。
    public static func spawnShell(
        command: String, rows: Int32, cols: Int32
    ) -> CortaBridgeSession? {
        CortaBridgeSession(
            executable: "/bin/zsh", arguments: ["-f", "-c", command],
            rows: rows, cols: cols)
    }

    private init(owned session: TerminalSession) {
        self.session = session
        session.onOutput = { [weak self] in self?.scheduleWake() }
        session.onChildExit = { [weak self] exit in
            guard let self else { return }
            self.lock.lock()
            self.phase = 1
            switch exit {
            case .exited(let code): self.exitCode = code
            case .signalled(let sig): self.exitCode = 128 + sig
            }
            self.lock.unlock()
            self.scheduleWake()
        }
        session.start()
    }

    // MARK: - 输入

    public func write(_ bytes: UnsafePointer<UInt8>, count: Int32) {
        _ = session.write(Array(UnsafeBufferPointer(start: bytes, count: Int(count))))
    }

    public func writePaste(_ bytes: UnsafePointer<UInt8>, count: Int32) {
        // bracketed paste 结束序列 ESC[201~（核心 write(paste:closing:) 语义，取消切割时最后单独发）。
        let closing: [UInt8] = [0x1b, 0x5b, 0x32, 0x30, 0x31, 0x7e]
        _ = session.write(paste: [Array(UnsafeBufferPointer(start: bytes, count: Int(count)))], closing: closing)
    }

    public func resize(rows: Int32, cols: Int32) {
        session.resize(to: TerminalSize(
            rows: UInt16(max(rows, 1)), columns: UInt16(max(cols, 1))))
    }

    // MARK: - 鼠标上报状态（只读；事件编码在 C++ 侧）

    /// 应用请求的鼠标跟踪模式：0=off / 1000=normal / 1002=buttonEvent / 1003=anyEvent。
    /// 读 Corta 的复合值 `sgrMouseTrackingMode`（TerminalSession+State.swift）：它把
    /// `mouseTrackingMode` 与 `isSgrMouseEncodingEnabled` 在**同一把锁**下合并，SGR 编码
    /// 未开时恒为 `.off`。这正是本桥需要的语义——X10/UTF8 编码本桥不产出，非 SGR 的
    /// 跟踪等同于关（见 terminal_backend_mac.cpp 注释）。
    public func mouseTrackingMode() -> Int32 {
        Int32(session.sgrMouseTrackingMode.rawValue)
    }

    /// 是否可以按 SGR（?1006）规则上报鼠标。Corta 未单独公开 `isSgrMouseEncodingEnabled`，
    /// 只能由同一复合值反推：非 off ⇒ 跟踪开 **且** SGR 编码开，缺一不可上报。
    /// 与 mouseTrackingMode() 读同一状态，不额外加锁次序（两侧都是锁内单次读）。
    public func sgrMouseEncodingEnabled() -> Bool {
        session.sgrMouseTrackingMode != .off
    }

    /// 备屏（全屏 TUI）中——页面据此决定滚轮走应用还是本地回滚。
    /// 直接读 Corta 公开的 `isAlternateScreenActive`（TerminalSession+State.swift:230）。
    public func altscreenActive() -> Bool {
        session.isAlternateScreenActive
    }

    /// DECSET 1004 焦点事件上报已开启。
    public func focusReporting() -> Bool {
        session.isFocusReportingEnabled
    }

    /// kitty 键盘协议栈顶 flags（CSI ? u 查询同值；只含 disambiguate/reportEventTypes）。
    public func keyboardProtocolFlags() -> Int32 {
        Int32(session.keyboardEnhancements.rawValue)
    }

    /// DECSCUSR 光标形状。Corta 的 `cursorStyleIsExplicit=false`（程序发 0 或从未设置）
    /// 映射为 -1=未指定；否则返回 xterm 参数值（1/2 块、3/4 下划线、5/6 竖线）。
    public func cursorShape() -> Int32 {
        let grid = snapshotForRead()
        guard grid.cursorStyleIsExplicit else { return -1 }
        switch grid.cursorStyle {
        case .blinkingBlock: return 1
        case .block: return 2
        case .blinkingUnderline: return 3
        case .underline: return 4
        case .blinkingBar: return 5
        case .bar: return 6
        }
    }

    /// DECSET 2026 同步输出（只报状态，渲染层不改）。
    public func syncedOutputActive() -> Bool {
        session.isSynchronizedOutputEnabled
    }

    /// OSC 0/2 窗口标题（Corta windowTitle；空 = 未设置/不可用）。
    public func title(
        _ out: UnsafeMutablePointer<UInt8>, capacity: Int32
    ) -> Bool {
        guard let title = session.windowTitle, !title.isEmpty else { return false }
        return Self.copyUTF8(title, to: out, capacity: capacity)
    }

    /// bell 边沿（Corta takeBell：一次一真；无响铃返回 false）。
    /// bug#667：takeDynamicColors 走的 takeFrameState 会 take 走 bell 边沿，
    /// 转存 pendingBell 在此补发——边沿最多晚一帧，不丢。
    public func takeBell() -> Bool {
        if session.takeBell() { return true }
        lock.lock(); defer { lock.unlock() }
        if pendingBell {
            pendingBell = false
            return true
        }
        return false
    }

    /// OSC 52 写方向排空（need#490）：核心已解 base64 + 消毒并把待写文本排队
    /// （Terminal.takeClipboardCopyRequest）。一次取一条，true=out 已写入 UTF-8。
    /// 读方向由核心拒绝（SECURITY §6，query 永不回话），本桥不提供读取入口。
    public func takeClipboardWrite(
        _ out: UnsafeMutablePointer<UInt8>, capacity: Int32
    ) -> Bool {
        guard let request = session.takeClipboardCopyRequest() else { return false }
        return Self.copyUTF8(request.text, to: out, capacity: capacity)
    }

    // MARK: - 动态默认色（OSC 10/11，bug#667）

    /// 宿主播种：DevDesk 从自己的色板推默认前景/底色。核心契约
    /// （Terminal.dynamicColors 文档：seeded by the app from its palette, so a
    /// query answers with what is drawn; read back to render what the child set）
    /// 经 TerminalSession.updateTheme 落地：spawn 后 overrides 尚空 → 本调用即完整
    /// 播种（defaults+当前值同步）；既有会话重播时子进程改写按核心契约存活
    /// （answer 与渲染同读 state.dynamicColors，不撕裂）。
    /// cursor/selection 维持核心缺省（宿主自绘，不经查询面）。
    public func seedDefaultColors(fgRGBA: UInt32, bgRGBA: UInt32, isDark: Bool) {
        let colors = DynamicColors(
            foreground: Self.rgbFromRGBA(fgRGBA), background: Self.rgbFromRGBA(bgRGBA))
        lock.lock()
        seededFg = colors.foreground
        seededBg = colors.background
        lock.unlock()
        session.updateTheme(colors: colors, isDark: isDark)
    }

    /// 当前生效动态默认色 + 子进程改写标志（快照读回，与 readSnapshot 同线程规则）。
    /// 经核心 takeFrameState 一次锁内取齐；它顺带 take 走 bell 边沿，转存 pendingBell。
    /// 改写判定 = 与播种值比对（核心不外露 overrides 集）：相等即视为未改写——
    /// 子进程恰好设成播种值时两种取值像素等价，判定偏差无视觉后果。
    public func takeDynamicColors() -> BridgeDynamicColors {
        let fs = session.takeFrameState()
        let current = fs.colors.dynamicColors
        var out = BridgeDynamicColors()
        out.fg = Self.rgbaOfRGB(current.foreground)
        out.bg = Self.rgbaOfRGB(current.background)
        lock.lock()
        if fs.rangBell { pendingBell = true }
        let fgSeed = seededFg
        let bgSeed = seededBg
        lock.unlock()
        out.fgOverridden = (fgSeed != nil && current.foreground != fgSeed!) ? 1 : 0
        out.bgOverridden = (bgSeed != nil && current.background != bgSeed!) ? 1 : 0
        return out
    }

    private static func rgbFromRGBA(_ rgba: UInt32) -> RGB {
        RGB(red: UInt8((rgba >> 16) & 0xff), green: UInt8((rgba >> 8) & 0xff),
            blue: UInt8(rgba & 0xff))
    }

    private static func rgbaOfRGB(_ rgb: RGB) -> UInt32 {
        (UInt32(rgb.red) << 16) | (UInt32(rgb.green) << 8) | UInt32(rgb.blue)
    }

    /// 当前工作目录：Corta 优先返回已确认的 OSC 7 路径，无上报时回落内核前台进程组 cwd。
    public func currentWorkingDirectory(
        _ out: UnsafeMutablePointer<UInt8>, capacity: Int32
    ) -> Bool {
        guard let dir = session.currentDirectory, !dir.isEmpty else { return false }
        return Self.copyUTF8(dir, to: out, capacity: capacity)
    }

    // MARK: - 快照（主线程拉取）

    /// 回看/选区读取用的同代际快照。不持锁调 session.snapshot()（避免阻塞主线程每帧
    /// 的 pendingGeneration/status 轮询）；拷贝期间代际若推进，本次按旧代际入缓存，
    /// 下次调用的代际比对自然重取。
    private func snapshotForRead() -> Grid {
        lock.lock()
        let gen = generation
        if let grid = cachedGrid, cachedGridGeneration == gen {
            lock.unlock()
            return grid
        }
        lock.unlock()
        let grid = session.snapshot()
        lock.lock()
        cachedGrid = grid
        cachedGridGeneration = gen
        lock.unlock()
        return grid
    }

    /// 拉取平铺缓冲。返回 false = 网格超 capacity（溢出契约，不部分拷贝）。
    /// 与 readSnapshot 共用 snapshotForRead()：frame 与回滚计数/累计推入必须同一
    /// generation，否则大输出接缝处上滚视口会整块跳行/重复。
    /// 边界用 UnsafeMutableRawPointer（void*）：typed `UnsafeMutablePointer<Struct>`
    /// 参数会被 C++ interop 丢弃（实测）；Swift 侧 rebind 回类型指针。
    public func snapshotCells(
        meta: UnsafeMutableRawPointer, cells: UnsafeMutableRawPointer, capacity: Int32
    ) -> Bool {
        fillCells(snapshotForRead(), meta: meta, cells: cells, capacity: capacity)
    }

    /// 一帧一致性读取：可视网格 + 回滚行数 + 累计推入都取自同一个 snapshotForRead()
    /// 快照（同一 generation / 同一把锁），杜绝分次调用跨代混源。
    public func readSnapshot(
        meta: UnsafeMutableRawPointer, cells: UnsafeMutableRawPointer, capacity: Int32,
        scrollbackCount: UnsafeMutablePointer<Int32>,
        totalPushed: UnsafeMutablePointer<Int64>
    ) -> Bool {
        let grid = snapshotForRead()
        guard fillCells(grid, meta: meta, cells: cells, capacity: capacity) else {
            return false
        }
        scrollbackCount.pointee = Int32(grid.scrollback.count)
        totalPushed.pointee = Int64(grid.scrollback.totalPushed)
        return true
    }

    /// 当前屏（主/备屏由核心按 ?1049 切换）内联图片放置表，只读。返回条数（zIndex
    /// 升序，同 z 按传输序）；capacity 不足返回 -1（不部分拷贝）。与 readSnapshot
    /// 共用 snapshotForRead() 快照：placement/像素尺寸/store 代际同代际。
    public func imagePlacements(_ out: UnsafeMutableRawPointer, capacity: Int32) -> Int32 {
        let table = snapshotForRead().imagePlacements
        let placements = table.placementList()
        guard placements.count <= Int(capacity) else { return -1 }
        let outPtr = out.assumingMemoryBound(to: BridgeImagePlacement.self)
        for (i, p) in placements.enumerated() {
            var row = BridgeImagePlacement()
            row.imageID = p.imageID.rawValue
            row.placementID = p.id.rawValue
            row.row = Int32(clamping: p.row)
            row.column = Int32(clamping: p.column)
            row.columns = Int32(clamping: p.columns ?? 0)
            row.rows = Int32(clamping: p.rows ?? 0)
            row.baseScrollbackTotal = Int64(clamping: p.baseScrollbackTotal)
            row.zIndex = Int32(clamping: p.zIndex)
            let image = table.image(p.imageID)
            var pixelWidth = p.displayPixelWidth ?? 0
            var pixelHeight = p.displayPixelHeight ?? 0
            if (pixelWidth <= 0 || pixelHeight <= 0), let image {
                if let dims = KittyGraphics.encodedDimensions(image.bytes) {
                    if pixelWidth <= 0 { pixelWidth = dims.width }
                    if pixelHeight <= 0 { pixelHeight = dims.height }
                } else {
                    if pixelWidth <= 0 { pixelWidth = image.width }
                    if pixelHeight <= 0 { pixelHeight = image.height }
                }
            }
            row.pixelWidth = Int32(clamping: pixelWidth)
            row.pixelHeight = Int32(clamping: pixelHeight)
            row.generation = Int64(clamping: table.storeGeneration(for: p.imageID) ?? 0)
            outPtr[i] = row
        }
        return Int32(placements.count)
    }

    /// 图片原始编码字节数（PNG/JPEG/RGB...）；0 = 无此图。
    public func imageByteCount(_ imageID: UInt32) -> Int32 {
        let id = KittyGraphics.ImageID(rawValue: imageID)
        guard let bytes = snapshotForRead().imagePlacements.image(id)?.bytes else { return 0 }
        return Int32(clamping: bytes.count)
    }

    /// 拷贝图片原始编码字节；返回字节数，-1 = 无此图，-2 = 容量不足。
    public func imageBytes(
        _ imageID: UInt32, _ out: UnsafeMutableRawPointer, capacity: Int32
    ) -> Int32 {
        let id = KittyGraphics.ImageID(rawValue: imageID)
        guard let bytes = snapshotForRead().imagePlacements.image(id)?.bytes else { return -1 }
        guard bytes.count <= Int(capacity) else { return -2 }
        if !bytes.isEmpty {
            bytes.withUnsafeBytes { src in
                if let base = src.baseAddress { out.copyMemory(from: base, byteCount: bytes.count) }
            }
        }
        return Int32(bytes.count)
    }

    /// OSC 8 显式超链接：该 cell 的 URL（无链接/越界 = nil）。与快照同代际只读。
    public func hyperlinkURL(row: Int32, column: Int32) -> String? {
        let grid = snapshotForRead()
        guard row >= 0, Int(row) < grid.rows, column >= 0, Int(column) < grid.columns else {
            return nil
        }
        let id = grid[Int(row), Int(column)].hyperlink
        guard !id.isNone else { return nil }
        return grid.hyperlinks.url(for: id)
    }

    /// 屏上一行的 OSC 8 id 数组（0=无链接）：返回列数，越界/超容量 = 0。
    public func rowHyperlinkIDs(
        row: Int32, out: UnsafeMutablePointer<UInt16>, capacity: Int32
    ) -> Int32 {
        let grid = snapshotForRead()
        guard row >= 0, Int(row) < grid.rows else { return 0 }
        let cols = grid.columns
        guard cols <= Int(capacity) else { return 0 }
        for c in 0..<cols {
            out[c] = grid[Int(row), c].hyperlink.rawValue
        }
        return Int32(cols)
    }

    /// OSC 133 命令记录（旧→新）。capacity 不足返回 -1（不部分拷贝）。
    /// 三个可选字段用 Int32.min 哨兵；endRow 无值 = 仍在运行。
    public func commandRecords(_ out: UnsafeMutableRawPointer, capacity: Int32) -> Int32 {
        let records = Array(session.commandRecords.recordsInOrder)
        guard records.count <= Int(capacity) else { return -1 }
        let outPtr = out.assumingMemoryBound(to: BridgeCommandRecord.self)
        for (i, r) in records.enumerated() {
            var row = BridgeCommandRecord()
            row.id = Int32(clamping: r.id)
            row.promptRow = Int32(clamping: r.promptRow)
            row.outputStartRow = r.outputStartRow.map { Int32(clamping: $0) } ?? Int32.min
            row.endRow = r.endRow.map { Int32(clamping: $0) } ?? Int32.min
            row.exitStatus = r.exitStatus.map { Int32(clamping: $0) } ?? Int32.min
            outPtr[i] = row
        }
        return Int32(records.count)
    }

    private func fillCells(
        _ grid: Grid, meta: UnsafeMutableRawPointer, cells: UnsafeMutableRawPointer,
        capacity: Int32
    ) -> Bool {
        let metaOut = meta.assumingMemoryBound(to: BridgeCellMeta.self)
        let cellsOut = cells.assumingMemoryBound(to: BridgeCell.self)
        let rows = grid.rows, cols = grid.columns
        if rows * cols > Int(capacity) { return false }
        metaOut.pointee.rows = Int32(rows)
        metaOut.pointee.cols = Int32(cols)
        metaOut.pointee.cursorRow = Int32(grid.cursor.row)
        metaOut.pointee.cursorCol = Int32(grid.cursor.column)
        for r in 0..<rows {
            for c in 0..<cols {
                cellsOut[r * cols + c] = Self.bridgeCell(grid[r, c])
            }
        }
        return true
    }

    /// 单 cell → BridgeCell 映射（可见网格与回滚行共用，保证同编码）。
    /// 池 bug248：宽字对（.wide lead + .wideSpacer）必须映射成
    ///   lead  → cp=汉字,  width=2
    ///   spacer→ cp=0,     width=0
    /// 与 libvterm 后端（terminal_vterm_core.cpp translateCell）同一契约，
    /// 下游 rowSliceText 靠「跳过 cp==0 的零宽占位格」拼出连续的 "杭州"。
    ///
    /// 旧实现用 `cell.grapheme.isNone ? 1 : 2` 判宽——错了：Corta 的
    /// 宽字 lead 与 spacer **都** 满足 grapheme.isNone（grapheme 只标记
    /// 超出单 scalar 的 cluster），于是两者都被记成 width=1，而 spacer
    /// 的 scalar 是真实 0x20 空格 → 终端文本变成 "杭 州 今 天 天 气"，
    /// 中文永远无法连续匹配（UI 渲染看不出，只有文本提取是脏的）。
    /// 正确判据是 Corta 自己打的属性位：.wide / .wideSpacer。
    private static func bridgeCell(_ cell: Cell) -> BridgeCell {
        let isSpacer = cell.attributes.contains(.wideSpacer)
        let isWide = cell.attributes.contains(.wide)
        var bc = BridgeCell()
        bc.cp = isSpacer ? 0 : cell.scalar
        bc.fg = cell.foreground.rawValue
        bc.bg = cell.background.rawValue
        bc.attrs = cell.attributes.rawValue
        bc.width = isSpacer ? 0 : (isWide ? 2 : 1)
        return bc
    }

    // MARK: - 回滚与选区文本（POC-3）

    /// 已推入 scrollback 的总行数。
    public func scrollbackCount() -> Int32 {
        Int32(snapshotForRead().scrollback.count)
    }

    /// 读 scrollback 第 index 行（0=最旧）UTF-8 文本；容量不足或越界返回 false。
    public func scrollbackLineText(
        _ index: Int32, _ out: UnsafeMutablePointer<UInt8>, capacity: Int32
    ) -> Bool {
        let grid = snapshotForRead()
        let sb = grid.scrollback
        guard Int(index) < sb.count else { return false }
        var text = ""
        // 宽字右侧占位格（.wideSpacer）的 scalar 是真实空格，直接 append 会让历史文本
        // 每遇一个 CJK 多一个空格；与 bridgeCell 的 width=0 契约同口径跳过。
        for cell in sb[Int(index)].cells
        where cell.scalar != 0 && !cell.attributes.contains(.wideSpacer) {
            if let scalar = Unicode.Scalar(cell.scalar) { text.unicodeScalars.append(scalar) }
        }
        return Self.copyUTF8(text, to: out, capacity: capacity)
    }

    /// 回滚第 index 行全部 cell 写入调用方缓冲；返回 cell 数，越界/超缓冲返回 -1。
    /// 与 snapshotCells 同一 BridgeCell 映射（历史行与屏幕同一编码）。
    public func scrollbackRowCells(
        _ index: Int32, _ cells: UnsafeMutableRawPointer, capacity: Int32
    ) -> Int32 {
        guard index >= 0 else { return -1 }
        let sb = snapshotForRead().scrollback
        guard Int(index) < sb.count else { return -1 }
        let line = sb[Int(index)]
        guard line.cells.count <= Int(capacity) else { return -1 }
        let out = cells.assumingMemoryBound(to: BridgeCell.self)
        for (i, cell) in line.cells.enumerated() { out[i] = Self.bridgeCell(cell) }
        return Int32(line.cells.count)
    }

    /// 累计推入回滚的行数（Corta Scrollback.totalPushed；裁旧/reflow 不回退）。
    /// 与 readSnapshot 同源：取 snapshotForRead() 缓存快照的同一 generation 值。
    public func scrollbackTotalPushed() -> Int64 {
        Int64(snapshotForRead().scrollback.totalPushed)
    }

    /// 选区矩形→文本提取（所见即所得走核心 Selection.text；Phase 2 接 UI，本签名即 POC-3 API 存在性验证）。
    public func selectionText(
        rowStart: Int32, colStart: Int32, rowEnd: Int32, colEnd: Int32,
        _ out: UnsafeMutablePointer<UInt8>, capacity: Int32
    ) -> Bool {
        Self.copyUTF8(selectionString(
            rowStart: rowStart, colStart: colStart, rowEnd: rowEnd, colEnd: colEnd),
            to: out, capacity: capacity)
    }

    /// 选区文本的 UTF-8 字节数（不含结尾 NUL）。调用方据此分配缓冲后调 selectionText，
    /// 大选区不再受固定缓冲截断（整屏×多行可超 8K）。
    public func selectionTextSize(
        rowStart: Int32, colStart: Int32, rowEnd: Int32, colEnd: Int32
    ) -> Int32 {
        Int32(selectionString(
            rowStart: rowStart, colStart: colStart, rowEnd: rowEnd, colEnd: colEnd).utf8.count)
    }

    private func selectionString(
        rowStart: Int32, colStart: Int32, rowEnd: Int32, colEnd: Int32
    ) -> String {
        let grid = snapshotForRead()
        let range = SelectionRange(
            anchor: SelectionPoint(row: Int(rowStart), column: Int(colStart)),
            head: SelectionPoint(row: Int(rowEnd), column: Int(colEnd)))
        return Selection.text(of: range, in: grid)
    }

    private static func copyUTF8(
        _ text: String, to out: UnsafeMutablePointer<UInt8>, capacity: Int32
    ) -> Bool {
        let bytes = Array(text.utf8)
        guard bytes.count < Int(capacity) else { return false }
        for (i, b) in bytes.enumerated() { out[i] = b }
        out[bytes.count] = 0
        return true
    }

    // MARK: - 状态与唤醒

    public func status() -> BridgeStatus {
        lock.lock(); defer { lock.unlock() }
        var s = BridgeStatus()
        s.phase = phase
        s.exitCode = exitCode
        return s
    }

    /// 注册唤醒回调（EUI 主线程触发；stop 后保证静默）。
    /// C 函数指针以 void* 跨界（Swift 闭包参数不上 C++ interop 面，实测）：
    /// cb = 指向 `void fn(void* ctx)` 的指针，内部还原调用。
    public func setWakeCallback(cb: UnsafeMutableRawPointer?, ctx: UnsafeMutableRawPointer?) {
        lock.lock()
        wakeFnPtr = cb
        wakeCtx = ctx
        lock.unlock()
    }

    public func clearWakeCallback() {
        lock.lock()
        wakeFnPtr = nil
        wakeCtx = nil
        lock.unlock()
    }

    public func stop() {
        lock.lock()
        stopped = true
        lock.unlock()
        session.stop()
    }

    /// shell 自身（PTY 子进程）pid（bug512）。Corta 的 `PTY.processIdentifier` 就是
    /// 被 spawn 的 shell（POSIX_SPAWN_SETSID：同时是会话/进程组 id）。关闭确认据此
    /// 查「shell 之下有无后代进程」。用 `session.pty` 而非再造一条 spawn 通道。
    public func childPid() -> Int64 {
        Int64(session.pty.processIdentifier)
    }

    /// 合并唤醒（审计 P3-D）：pending 未消费前不再 enqueue，读线程风暴只产生一个主队列 block。
    /// DevDesk 集成主路径：每帧 poll 该计数（原子读），变化才 snapshot（技术卡 §5.3 收敛：
    /// GLFW 主循环不泵 GCD 主队列，trampoline 通路留作 POC/未来 timer 用）。
    public func pendingGeneration() -> Int32 {
        lock.lock(); defer { lock.unlock() }
        return generation
    }

    private func scheduleWake() {
        lock.lock()
        generation &+= 1
        lock.unlock()
        let shouldEnqueue = lock.withLock {
            if stopped || wakePending { return false }
            wakePending = true
            return true
        }
        guard shouldEnqueue else { return }
        DispatchQueue.main.async { [weak self] in
            guard let self else { return }
            let fnCtx: (UnsafeMutableRawPointer?, UnsafeMutableRawPointer?)? = self.lock.withLock {
                self.wakePending = false
                // 第 4 拆除规则：stop 后在途 block 静默。
                guard !self.stopped, let fnPtr = self.wakeFnPtr else { return nil }
                return (fnPtr, self.wakeCtx)
            }
            guard let (fnPtr, ctx) = fnCtx else { return }
            let fn = unsafeBitCast(fnPtr, to: (@convention(c) (UnsafeMutableRawPointer?) -> Void).self)
            fn(ctx)
        }
    }
}
