// swift scripts/measure-longshot.swift [rounds]
// Run with BloodSnap idle, Accessibility access and an unobstructed main display.
import AppKit

func fail(_ message: String) -> Never {
    FileHandle.standardError.write(Data("measure-longshot: \(message)\n".utf8))
    exit(1)
}

func footprint(_ pid: pid_t) -> UInt64? {
    var usage = rusage_info_v4()
    let rc = withUnsafeMutablePointer(to: &usage) {
        $0.withMemoryRebound(to: rusage_info_t?.self, capacity: 1) {
            proc_pid_rusage(pid, RUSAGE_INFO_V4, $0)
        }
    }
    return rc == 0 ? usage.ri_phys_footprint : nil
}

func isWorker(_ pid: pid_t) -> Bool {
    // KERN_PROCARGS2 starts with argc, executable path, padding, argv[0], argv[1].
    var mib = [CTL_KERN, KERN_PROCARGS2, pid]
    var size = Int(ARG_MAX)
    var data = [UInt8](repeating: 0, count: size)
    guard sysctl(&mib, 3, &data, &size, nil, 0) == 0 else { return false }
    let parts = data.prefix(size).dropFirst(MemoryLayout<Int32>.size).split(separator: 0, maxSplits: 3)
    return parts.count >= 3 && parts[2].elementsEqual("--longshot-worker".utf8)
}

func workerPID(_ parent: pid_t) -> pid_t? {
    var children = [pid_t](repeating: 0, count: 64)
    let count = children.withUnsafeMutableBytes {
        proc_listchildpids(parent, $0.baseAddress, Int32($0.count))
    }
    guard count >= 0 else { fail("cannot enumerate children of \(parent)") }
    return children.prefix(Int(count)).first(where: isWorker)
}

struct Samples {
    var worker: pid_t?
    var parentPeak: UInt64 = 0
    var workerPeak: UInt64 = 0
    var totalPeak: UInt64 = 0
    var total: UInt64 = 0

    mutating func sample(_ parent: pid_t) {
        if worker == nil { worker = workerPID(parent) }
        guard let main = footprint(parent) else { fail("cannot sample BloodSnap pid \(parent)") }
        let child = worker.flatMap(footprint) ?? 0
        total = main + child
        totalPeak = max(totalPeak, total)
        parentPeak = max(parentPeak, main)
        workerPeak = max(workerPeak, child)
    }
}

func attribute(_ element: AXUIElement, _ name: String) -> Any? {
    var value: CFTypeRef?
    guard AXUIElementCopyAttributeValue(element, name as CFString, &value) == .success else { return nil }
    return value
}

func children(_ element: AXUIElement) -> [AXUIElement] {
    attribute(element, "AXChildren") as? [AXUIElement] ?? []
}

func press(_ element: AXUIElement, titles: [String]) -> Bool {
    if let title = attribute(element, "AXTitle") as? String, titles.contains(title) {
        return AXUIElementPerformAction(element, "AXPress" as CFString) == .success
    }
    return children(element).contains { press($0, titles: titles) }
}

func preview(_ pid: pid_t) -> AXUIElement? {
    let windows = attribute(AXUIElementCreateApplication(pid), "AXWindows") as? [AXUIElement] ?? []
    return windows.first {
        ["长截图", "長截圖", "Scrolling capture"].contains(attribute($0, "AXTitle") as? String ?? "")
    }
}

func settle(_ seconds: Double) {
    RunLoop.current.run(until: Date().addingTimeInterval(seconds))
}

func selectArea(_ pid: pid_t) {
    let app = AXUIElementCreateApplication(pid)
    guard let menu = attribute(app, "AXExtrasMenuBar"),
          let icon = children(menu as! AXUIElement).first
    else { fail("cannot find BloodSnap menu on \(pid)") }
    // The status item can time out while AppKit tracks the opened menu.
    AXUIElementPerformAction(icon, "AXPress" as CFString)
    settle(0.2)
    guard press(menu as! AXUIElement, titles: ["滚动长截图", "捲動長截圖", "Scrolling Capture"]) else { fail("cannot select Scrolling Capture in the menu bar") }
    settle(1)
    let windows = CGWindowListCopyWindowInfo(.optionOnScreenOnly, 0) as? [[String: Any]] ?? []
    let area = CGRect(x: 54, y: 80, width: 1000, height: 700)
    guard windows.contains(where: {
        guard $0["kCGWindowOwnerPID"] as? pid_t == pid,
              let bounds = $0["kCGWindowBounds"] as? NSDictionary,
              let frame = CGRect(dictionaryRepresentation: bounds) else { return false }
        return frame.contains(area)
    }) else { fail("missing main display selection overlay") }
    for type in [CGEventType.leftMouseDown, .leftMouseDragged, .leftMouseUp] {
        let point = type == .leftMouseDown ? area.origin : CGPoint(x: area.maxX, y: area.maxY)
        guard let event = CGEvent(mouseEventSource: nil, mouseType: type, mouseCursorPosition: point,
                                  mouseButton: .left) else { fail("cannot create mouse event") }
        event.setIntegerValueField(.mouseEventClickState, value: 1)
        event.post(tap: .cghidEventTap)
        settle(0.12)
    }
}

final class TestPage: NSView {
    var offset = 0
    override var isFlipped: Bool { true }
    override func draw(_ dirtyRect: NSRect) {
        NSColor.white.setFill()
        bounds.fill()
        for i in (offset / 27)...((offset + 800) / 27) {
            let y = i * 27 - offset
            NSColor(calibratedHue: CGFloat(i * 31 % 101) / 101, saturation: 0.7,
                    brightness: 0.72, alpha: 1).setFill()
            NSRect(x: 0, y: y, width: 1050, height: 2).fill()
            for j in 0..<8 {
                ("Row \(i) · \(j * i % 127)" as NSString).draw(at: NSPoint(x: j * 128 + 3, y: y + 3),
                    withAttributes: [.font: NSFont.systemFont(ofSize: 16), .foregroundColor: NSColor.black])
            }
        }
    }
}

func mib(_ bytes: UInt64) -> String { String(format: "%.2f", Double(bytes) / 1048576) }

func measure(_ round: Int, parent: pid_t, page: TestPage) {
    guard workerPID(parent) == nil, preview(parent) == nil else { fail("capture already active") }
    page.offset = 0
    page.display()
    settle(0.1)
    guard let idle = footprint(parent) else { fail("cannot read parent footprint") }
    let queue = DispatchQueue(label: "sample", qos: .userInitiated)
    let timer = DispatchSource.makeTimerSource(flags: .strict, queue: queue)
    var samples = Samples()
    timer.setEventHandler { samples.sample(parent) }
    timer.schedule(deadline: .now(), repeating: .milliseconds(20))
    timer.resume()
    selectArea(parent)
    settle(1.6)
    let owner = queue.sync { samples.worker ?? parent }
    guard let panel = preview(owner) else { fail("missing preview on pid \(owner)") }
    for i in 1...30 {
        page.offset = i * 103
        page.display()
        settle(0.14)
    }
    settle(1)
    let status = children(panel).compactMap { attribute($0, "AXValue") as? String }
    guard press(panel, titles: ["停止", "Stop"]) else { fail("cannot stop capture") }
    settle(1.5)
    timer.cancel()
    let result = queue.sync { samples.sample(parent); return samples }
    let exited = result.worker.map { kill($0, 0) == -1 && errno == ESRCH }
    print("round=\(round) parent=\(parent) worker=\(result.worker.map(String.init) ?? "none")",
          "status=\(status) idleMiB=\(mib(idle)) peakMiB=\(mib(result.totalPeak))",
          "parentPeakMiB=\(mib(result.parentPeak)) workerPeakMiB=\(mib(result.workerPeak))",
          "stopped1.5sMiB=\(mib(result.total)) workerExited=\(exited.map(String.init) ?? "n/a")")
    fflush(stdout)
    guard exited != false, workerPID(parent) == nil, preview(parent) == nil else { fail("capture still active") }
    guard result.worker == nil || result.workerPeak > 0 else { fail("missing worker samples") }
    guard status.contains("1000 × 3790 px") else { fail("unexpected stitched size") }
}

// Drive a child directly so Copy cannot modify the user's pasteboard.
func checkExport(_ executable: URL, page: TestPage) throws {
    let task = Process()
    task.executableURL = executable
    task.arguments = ["--longshot-worker"]
    guard let input = tmpfile(), let output = tmpfile() else { fail("tmpfile failed") }
    defer { fclose(input); fclose(output) }
    let control = FileHandle(fileDescriptor: fileno(input), closeOnDealloc: false)
    let png = FileHandle(fileDescriptor: fileno(output), closeOnDealloc: false)
    var request = Data()
    func field<T>(_ v: T) { withUnsafeBytes(of: v) { request.append(contentsOf: $0) } }
    field(CGMainDisplayID()); field(getpid()); field(CGRect(x: 54, y: 80, width: 1000, height: 700))
    field(0.9); field(UInt64(0))
    try control.write(contentsOf: request)
    task.standardInput = control; task.standardOutput = png
    try task.run()
    defer { if task.isRunning { task.terminate() } }
    settle(1.6)
    guard let panel = preview(task.processIdentifier) else { fail("no worker preview") }
    for i in 1...30 { page.offset = i * 103; page.display(); settle(0.14) }
    settle(1)
    guard press(panel, titles: ["复制", "複製", "Copy"]) else { fail("cannot finish PNG") }
    let deadline = Date().addingTimeInterval(15)
    while task.isRunning && Date() < deadline { settle(0.05) }
    guard !task.isRunning && task.terminationStatus == 10 else { fail("export did not complete") }
    try png.seek(toOffset: 0); try control.seek(toOffset: 0)
    guard let bytes = try png.readToEnd(), let image = NSBitmapImageRep(data: bytes),
          image.pixelsWide == 1000 && image.pixelsHigh == 3790,
          let small = try control.readToEnd(), let thumbnail = NSBitmapImageRep(data: small),
          max(thumbnail.pixelsWide,thumbnail.pixelsHigh) <= 600 else { fail("bad image or thumbnail") }
    // The selection begins 15 points into the page. Each row starts with a two-pixel rule.
    for i in 1...140 {
        let y = i * 27 - 15
        guard let rule = image.colorAt(x: 1, y: y)?.usingColorSpace(.sRGB),
              let blank = image.colorAt(x: 1, y: y-1)?.usingColorSpace(.sRGB),
              rule.saturationComponent > 0.4, blank.brightnessComponent > 0.95 else { fail("misaligned row \(i)") }
    }
    print("export verified 1000x3790, 140 rules, PNG \(bytes.count) bytes, preview \(thumbnail.pixelsWide)x\(thumbnail.pixelsHigh), worker exited")
}

let export = CommandLine.arguments.count == 3 && CommandLine.arguments[1] == "--export"
guard export || CommandLine.arguments.count <= 2, let rounds = Int(export ? "1" : CommandLine.arguments.dropFirst().first ?? "1"),
      rounds > 0 else { fail("usage: swift scripts/measure-longshot.swift [positive rounds | --export binary]") }
guard AXIsProcessTrusted() else { fail("Accessibility permission required") }
let readyBy = Date().addingTimeInterval(5)
func readyApps() -> [NSRunningApplication] {
    NSRunningApplication.runningApplications(withBundleIdentifier: "local.myss.app")
    .filter { app in
        guard let menu = attribute(AXUIElementCreateApplication(app.processIdentifier), "AXExtrasMenuBar")
        else { return false }
        return !children(menu as! AXUIElement).isEmpty
    }
}
var apps = readyApps()
while !export && apps.isEmpty && readyBy.timeIntervalSinceNow > 0 { settle(0.1); apps = readyApps() }
NSApplication.shared.setActivationPolicy(.prohibited)
let frame = NSRect(x: 40, y: CGDisplayBounds(CGMainDisplayID()).height - 845, width: 1040, height: 780)
let window = NSWindow(contentRect: frame, styleMask: .borderless, backing: .buffered, defer: false)
window.level = .floating
let page = TestPage(frame: window.contentView!.bounds)
window.contentView = page
window.orderFrontRegardless()
settle(0.3)
if export {
    try checkExport(URL(fileURLWithPath: CommandLine.arguments[2]), page: page)
} else {
    guard apps.count == 1, let parent = apps.first?.processIdentifier else { fail("start one BloodSnap instance") }
    for round in 1...rounds { autoreleasepool { measure(round, parent: parent, page: page) } }
}
