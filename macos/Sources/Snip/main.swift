import AppKit

// `Snip --write-iconset DIR` renders the app icon; used when bundling the app.
if let i = CommandLine.arguments.firstIndex(of: "--write-iconset"), i + 1 < CommandLine.arguments.count {
    _ = NSApplication.shared
    AppIcon.writeIconset(to: URL(fileURLWithPath: CommandLine.arguments[i + 1]))
    exit(0)
}

MainActor.assumeIsolated {
    let app = NSApplication.shared
    let delegate = AppDelegate()
    app.delegate = delegate
    app.setActivationPolicy(.accessory)
    app.run()
}
