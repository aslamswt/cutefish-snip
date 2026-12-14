import AppKit
import Carbon
import ServiceManagement
import UniformTypeIdentifiers

@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate, NSMenuDelegate {
    private var statusItem: NSStatusItem!
    private var hotKey: HotKey?
    private(set) var editor: EditorWindowController?
    private var capture: CaptureSession?
    private var pendingOpen: [URL] = []
    private var launched = false

    func applicationDidFinishLaunching(_ notification: Notification) {
        if Bundle.main.bundleIdentifier == nil { NSApp.applicationIconImage = AppIcon.image(size: 512) }
        NSApp.mainMenu = buildMainMenu()

        statusItem = NSStatusBar.system.statusItem(withLength: NSStatusItem.squareLength)
        let icon = symbol("scissors", 15, weight: .medium)
        icon.isTemplate = true
        statusItem.button?.image = icon
        statusItem.button?.toolTip = "Snip (⌘⇧2)"
        let menu = NSMenu()
        menu.delegate = self
        statusItem.menu = menu

        hotKey = HotKey(id: 1, keyCode: kVK_ANSI_2, modifiers: cmdKey | shiftKey) { [weak self] in
            self?.startSnip(delay: 0)
        }

        launched = true
        if let dir = Demo.outputDir {
            Task { @MainActor in await Demo.run(app: self, dir: dir) }
            return
        }
        if !pendingOpen.isEmpty {
            open(pendingOpen)
            pendingOpen = []
        } else if !UserDefaults.standard.bool(forKey: "welcomed") {
            UserDefaults.standard.set(true, forKey: "welcomed")
            showEditor()
        }
    }

    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
        showEditor()
        return true
    }

    func application(_ application: NSApplication, open urls: [URL]) {
        if launched { open(urls) } else { pendingOpen += urls }
    }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        editor?.flush()
        return .terminateNow
    }

    // MARK: snipping

    func startSnip(delay: Double) {
        guard capture == nil else { return }
        guard ensureScreenPermission() else { return }
        let editorWindow = editor?.window
        let editorWasVisible = editorWindow?.isVisible == true
        editor?.flush()
        editorWindow?.orderOut(nil)
        let wait = (editorWasVisible ? 0.25 : 0.05) + delay
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .seconds(wait))
            guard let self, self.capture == nil else { return }
            let session = CaptureSession(mode: Settings.shared.mode) { [weak self] image in
                guard let self else { return }
                self.capture = nil
                if let image {
                    self.didSnip(image)
                } else if editorWasVisible {
                    self.showEditor()
                }
            }
            self.capture = session
            session.start()
        }
    }

    private func didSnip(_ image: CGImage) {
        let s = Settings.shared
        if s.autoCopy { copyToPasteboard(image) }
        var saved: URL?
        if s.autoSave {
            do {
                saved = try saveSnip(image)
            } catch {
                NSLog("Snip: couldn't save: \(error.localizedDescription)")
            }
        }
        if s.openEditor {
            showEditor()
            editor?.setImage(image, savedURL: saved)
        } else {
            NSSound(named: "Tink")?.play()
            flashStatusIcon()
        }
    }

    private func flashStatusIcon() {
        let original = statusItem.button?.image
        let done = symbol("checkmark.circle.fill", 15, weight: .medium)
        done.isTemplate = true
        statusItem.button?.image = done
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .seconds(1.2))
            self?.statusItem.button?.image = original
        }
    }

    private func ensureScreenPermission() -> Bool {
        if CGPreflightScreenCaptureAccess() { return true }
        // Shows the system prompt the first time; afterwards it only returns false.
        if CGRequestScreenCaptureAccess() { return true }
        let alert = NSAlert()
        alert.messageText = "Snip needs permission to record the screen"
        alert.informativeText = "Turn on Snip in System Settings › Privacy & Security › Screen & System Audio Recording, then quit and reopen Snip."
        alert.addButton(withTitle: "Open System Settings")
        alert.addButton(withTitle: "Cancel")
        NSApp.activate()
        if alert.runModal() == .alertFirstButtonReturn,
           let url = URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture") {
            NSWorkspace.shared.open(url)
        }
        return false
    }

    func setMode(_ m: SnipMode) {
        Settings.shared.mode = m
        editor?.modeChanged()
    }

    // MARK: editor

    func showEditor() {
        if editor == nil { editor = EditorWindowController(app: self) }
        NSApp.setActivationPolicy(.regular)
        editor?.showWindow(nil)
        editor?.window?.makeKeyAndOrderFront(nil)
        NSApp.activate()
    }

    func editorClosed() {
        NSApp.setActivationPolicy(.accessory)
    }

    private func open(_ urls: [URL]) {
        guard let url = urls.first else { return }
        guard let image = loadImage(url) else {
            let alert = NSAlert()
            alert.messageText = "Snip can't open “\(url.lastPathComponent)”"
            alert.informativeText = "The file isn't an image Snip can read."
            alert.runModal()
            return
        }
        showEditor()
        editor?.setImage(image, savedURL: nil)
        editor?.window?.title = url.deletingPathExtension().lastPathComponent
    }

    // MARK: actions

    @objc func newSnip(_ sender: Any?) { startSnip(delay: 0) }

    @objc func snipFromTile(_ sender: NSButton) {
        let modes = SnipMode.allCases
        if sender.tag >= 0, sender.tag < modes.count { setMode(modes[sender.tag]) }
        startSnip(delay: 0)
    }

    @objc func snipDelayed(_ sender: NSMenuItem) { startSnip(delay: Double(sender.tag)) }

    @objc func pickMode(_ sender: NSMenuItem) {
        if let raw = sender.representedObject as? String, let m = SnipMode(rawValue: raw) { setMode(m) }
    }

    @objc func showEditorAction(_ sender: Any?) { showEditor() }

    @objc func openImage(_ sender: Any?) {
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [.image]
        panel.allowsMultipleSelection = false
        NSApp.activate()
        if panel.runModal() == .OK, let url = panel.url { open([url]) }
    }

    @objc func toggleAutoCopy(_ sender: Any?) { Settings.shared.autoCopy.toggle() }
    @objc func toggleAutoSave(_ sender: Any?) { Settings.shared.autoSave.toggle() }
    @objc func toggleOpenEditor(_ sender: Any?) { Settings.shared.openEditor.toggle() }

    @objc func chooseSaveFolder(_ sender: Any?) {
        let panel = NSOpenPanel()
        panel.canChooseFiles = false
        panel.canChooseDirectories = true
        panel.canCreateDirectories = true
        panel.prompt = "Use Folder"
        panel.directoryURL = Settings.shared.saveDir
        NSApp.activate()
        if panel.runModal() == .OK, let url = panel.url { Settings.shared.saveDir = url }
    }

    @objc func showSaveFolder(_ sender: Any?) {
        let dir = Settings.shared.saveDir
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        NSWorkspace.shared.open(dir)
    }

    @objc func toggleLaunchAtLogin(_ sender: Any?) {
        let service = SMAppService.mainApp
        do {
            if service.status == .enabled { try service.unregister() } else { try service.register() }
        } catch {
            let alert = NSAlert()
            alert.messageText = "Couldn't change Open at Login"
            alert.informativeText = "Move Snip to your Applications folder and try again.\n\n\(error.localizedDescription)"
            NSApp.activate()
            alert.runModal()
        }
    }

    // MARK: menus

    func menuNeedsUpdate(_ menu: NSMenu) {
        menu.removeAllItems()
        let s = Settings.shared

        let snip = item("New Snip", #selector(newSnip(_:)), key: "2")
        snip.keyEquivalentModifierMask = [.command, .shift]
        snip.image = symbol("plus.viewfinder")
        menu.addItem(snip)

        let delayItem = NSMenuItem(title: "Snip After Delay", action: nil, keyEquivalent: "")
        delayItem.image = symbol("timer")
        let delays = NSMenu()
        for d in [3, 5, 10] {
            let i = item("\(d) Seconds", #selector(snipDelayed(_:)))
            i.tag = d
            delays.addItem(i)
        }
        delayItem.submenu = delays
        menu.addItem(delayItem)

        menu.addItem(.separator())
        menu.addItem(.sectionHeader(title: "Mode"))
        for m in SnipMode.allCases {
            let i = item(m.title, #selector(pickMode(_:)))
            i.representedObject = m.rawValue
            i.image = symbol(m.symbol)
            i.state = s.mode == m ? .on : .off
            menu.addItem(i)
        }

        menu.addItem(.separator())
        menu.addItem(item("Show Snip Window", #selector(showEditorAction(_:))))
        menu.addItem(item("Open Image…", #selector(openImage(_:))))

        menu.addItem(.separator())
        menu.addItem(.sectionHeader(title: "After Snipping"))
        let copy = item("Copy to Clipboard", #selector(toggleAutoCopy(_:)))
        copy.state = s.autoCopy ? .on : .off
        menu.addItem(copy)
        let save = item("Save to “\(s.saveDir.lastPathComponent)”", #selector(toggleAutoSave(_:)))
        save.state = s.autoSave ? .on : .off
        menu.addItem(save)
        let open = item("Open in Editor", #selector(toggleOpenEditor(_:)))
        open.state = s.openEditor ? .on : .off
        menu.addItem(open)
        menu.addItem(item("Choose Save Folder…", #selector(chooseSaveFolder(_:))))
        menu.addItem(item("Show Save Folder", #selector(showSaveFolder(_:))))

        menu.addItem(.separator())
        let login = item("Open at Login", #selector(toggleLaunchAtLogin(_:)))
        login.state = SMAppService.mainApp.status == .enabled ? .on : .off
        menu.addItem(login)
        let quit = NSMenuItem(title: "Quit Snip", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        quit.target = NSApp
        menu.addItem(quit)
    }

    private func item(_ title: String, _ action: Selector, key: String = "") -> NSMenuItem {
        let i = NSMenuItem(title: title, action: action, keyEquivalent: key)
        i.target = self
        return i
    }

    private func buildMainMenu() -> NSMenu {
        let main = NSMenu()

        func add(_ title: String, _ items: [NSMenuItem]) -> NSMenu {
            let top = NSMenuItem()
            let menu = NSMenu(title: title)
            for i in items { menu.addItem(i) }
            top.submenu = menu
            main.addItem(top)
            return menu
        }

        func mi(_ title: String, _ action: Selector?, _ key: String = "",
                _ mods: NSEvent.ModifierFlags = .command) -> NSMenuItem {
            let i = NSMenuItem(title: title, action: action, keyEquivalent: key)
            i.keyEquivalentModifierMask = mods
            return i
        }

        _ = add("Snip", [
            mi("About Snip", #selector(NSApplication.orderFrontStandardAboutPanel(_:))),
            .separator(),
            mi("Hide Snip", #selector(NSApplication.hide(_:)), "h"),
            mi("Hide Others", #selector(NSApplication.hideOtherApplications(_:)), "h", [.command, .option]),
            mi("Show All", #selector(NSApplication.unhideAllApplications(_:))),
            .separator(),
            mi("Quit Snip", #selector(NSApplication.terminate(_:)), "q"),
        ])

        let snipItem = mi("New Snip", #selector(AppDelegate.newSnip(_:)), "n")
        _ = add("File", [
            snipItem,
            mi("Open…", #selector(AppDelegate.openImage(_:)), "o"),
            .separator(),
            mi("Close", #selector(NSWindow.performClose(_:)), "w"),
            mi("Save As…", #selector(EditorWindowController.saveSnipAs(_:)), "s"),
            .separator(),
            mi("Print…", #selector(EditorWindowController.printSnip(_:)), "p"),
        ])

        _ = add("Edit", [
            mi("Undo", #selector(EditorWindowController.snipUndo(_:)), "z"),
            mi("Redo", #selector(EditorWindowController.snipRedo(_:)), "z", [.command, .shift]),
            .separator(),
            mi("Cut", #selector(NSText.cut(_:)), "x"),
            mi("Copy", #selector(NSText.copy(_:)), "c"),
            mi("Paste", #selector(NSText.paste(_:)), "v"),
            mi("Select All", #selector(NSText.selectAll(_:)), "a"),
            .separator(),
            mi("Extract Text", #selector(EditorWindowController.extractText(_:)), "t"),
        ])

        _ = add("View", [
            mi("Zoom In", #selector(EditorWindowController.snipZoomIn(_:)), "="),
            mi("Zoom Out", #selector(EditorWindowController.snipZoomOut(_:)), "-"),
            mi("Zoom to Fit", #selector(EditorWindowController.snipZoomToFit(_:)), "0"),
            mi("Actual Size", #selector(EditorWindowController.snipActualSize(_:)), "1"),
        ])

        _ = add("Tools", Tool.allCases.map { t in
            let i = mi("\(t.title)  (\(t.key.uppercased()))", #selector(EditorWindowController.pickToolFromMenu(_:)))
            i.tag = t.rawValue
            i.image = symbol(t.symbol)
            return i
        })

        let windowMenu = add("Window", [
            mi("Minimize", #selector(NSWindow.performMiniaturize(_:)), "m"),
            mi("Zoom", #selector(NSWindow.performZoom(_:))),
        ])
        NSApp.windowsMenu = windowMenu
        return main
    }
}
