// Short-lived helper. Translation's language models are released on exit.
import Foundation
import Translation
import NaturalLanguage
import SwiftUI

@available(macOS 15, *)
private func translate(_ texts: [String], with session: TranslationSession) async throws -> [String] {
    let requests = texts.enumerated().map { TranslationSession.Request(sourceText: $0.element, clientIdentifier: String($0.offset)) }
    let responses = try await session.translations(from: requests)
    var result = Array(repeating: "", count: texts.count)
    for response in responses {
        if let id = response.clientIdentifier, let i = Int(id), result.indices.contains(i) { result[i] = response.targetText }
    }
    guard result.allSatisfy({ !$0.isEmpty }) else { exit(3) }
    return result
}

private func finish(_ result: [String]) -> Never {
    guard let data = try? JSONEncoder().encode(result) else { exit(2) }
    FileHandle.standardOutput.write(data)
    exit(0)
}

@available(macOS 15, *)
private struct Installer: View {
    var source: Locale.Language
    var target: Locale.Language
    var lines: [String]
    var body: some View {
        ProgressView("BloodSnap · Apple Translation").padding(24).translationTask(source: source, target: target) { session in
            do { finish(try await translate(lines, with: session)) } catch { exit(3) }
        }
    }
}

@main struct BloodSnapTranslate {
    @MainActor static func main() async {
        guard #available(macOS 15, *) else { exit(5) }
        guard (2...3).contains(CommandLine.arguments.count),
              let lines = try? JSONDecoder().decode([String].self, from: FileHandle.standardInput.readDataToEndOfFile()),
              !lines.isEmpty else { exit(2) }
        let requested = CommandLine.arguments.count == 3 ? CommandLine.arguments[2] : "auto"
        let code = requested == "auto" ? NLLanguageRecognizer.dominantLanguage(for: lines.prefix(24).joined(separator: "\n"))?.rawValue ?? "en" : requested
        let dst = CommandLine.arguments[1] == "auto" ? (code.hasPrefix("zh") ? "en" : "zh-Hans") : CommandLine.arguments[1]
        if code == dst { finish(lines) }
        let source = Locale.Language(identifier: code), target = Locale.Language(identifier: dst)
        let availability = await LanguageAvailability().status(from: source, to: target)
        if availability == .unsupported { exit(4) }
        if #available(macOS 26, *), availability == .installed {
            do { finish(try await translate(lines, with: TranslationSession(installedSource: source, target: target))) } catch { exit(3) }
        }
        let app = NSApplication.shared
        app.setActivationPolicy(.accessory)
        let window = NSWindow(contentViewController: NSHostingController(rootView: Installer(source: source, target: target, lines: lines)))
        window.title = "BloodSnap · Apple Translation"
        window.center()
        window.makeKeyAndOrderFront(nil)
        app.activate(ignoringOtherApps: true)
        _ = NotificationCenter.default.addObserver(forName: NSWindow.willCloseNotification, object: window, queue: .main) { _ in exit(3) }
        withExtendedLifetime(window) { app.run() }
    }
}
