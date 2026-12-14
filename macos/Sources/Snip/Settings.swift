import AppKit

enum SnipMode: String, CaseIterable {
    case rect, window, freeform, full

    var title: String {
        switch self {
        case .rect: return "Rectangle"
        case .window: return "Window"
        case .freeform: return "Freeform"
        case .full: return "Full Screen"
        }
    }

    var symbol: String {
        switch self {
        case .rect: return "rectangle.dashed"
        case .window: return "macwindow"
        case .freeform: return "lasso"
        case .full: return "display"
        }
    }

    var hint: String {
        switch self {
        case .rect: return "Drag to snip an area  ·  Esc to cancel"
        case .window: return "Click a window to snip it  ·  Esc to cancel"
        case .freeform: return "Draw around what you want to snip  ·  Esc to cancel"
        case .full: return "Click to snip this screen  ·  Esc to cancel"
        }
    }
}

final class Settings {
    static let shared = Settings()
    private let d = UserDefaults.standard

    private init() {
        d.register(defaults: [
            "autoCopy": true,
            "autoSave": true,
            "openEditor": true,
            "mode": SnipMode.rect.rawValue,
        ])
    }

    var autoCopy: Bool {
        get { d.bool(forKey: "autoCopy") }
        set { d.set(newValue, forKey: "autoCopy") }
    }

    var autoSave: Bool {
        get { d.bool(forKey: "autoSave") }
        set { d.set(newValue, forKey: "autoSave") }
    }

    var openEditor: Bool {
        get { d.bool(forKey: "openEditor") }
        set { d.set(newValue, forKey: "openEditor") }
    }

    var mode: SnipMode {
        get { SnipMode(rawValue: d.string(forKey: "mode") ?? "") ?? .rect }
        set { d.set(newValue.rawValue, forKey: "mode") }
    }

    var saveDir: URL {
        get {
            if let p = d.string(forKey: "saveDir") { return URL(fileURLWithPath: p, isDirectory: true) }
            return FileManager.default.homeDirectoryForCurrentUser
                .appendingPathComponent("Pictures/Screenshots", isDirectory: true)
        }
        set { d.set(newValue.path, forKey: "saveDir") }
    }
}
