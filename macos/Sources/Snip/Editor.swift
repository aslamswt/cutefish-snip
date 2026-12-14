import AppKit
import UniformTypeIdentifiers
import Vision

extension NSToolbarItem.Identifier {
    static let newSnip = Self("newSnip")
    static let mode = Self("mode")
    static let tools = Self("tools")
    static let history = Self("history")
    static let ocr = Self("ocr")
    static let copySnip = Self("copySnip")
    static let save = Self("save")
    static let share = Self("share")
}

final class EditorWindowController: NSWindowController, NSWindowDelegate, NSToolbarDelegate, CanvasDelegate,
                                    NSSharingServicePickerToolbarItemDelegate, NSMenuItemValidation {
    private weak var app: AppDelegate?
    private(set) var canvas: CanvasView?
    private let content = BackgroundView()
    private var startView: StartView!
    private let palette = Palette()
    private let sizePill = Pill()
    private var zoomBar: ZoomBar!
    private let toast = Pill(bold: true)
    private var toolsGroup: NSToolbarItemGroup?
    private var modeItem: NSMenuToolbarItem?
    private var savedURL: URL?          // file kept in sync with edits (the auto-saved snip or a Save As)
    private var copiedIndex = 0
    private var copyGeneration = 0
    private var toastGeneration = 0

    init(app: AppDelegate) {
        self.app = app
        let w = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 1120, height: 740),
                         styleMask: [.titled, .closable, .miniaturizable, .resizable],
                         backing: .buffered, defer: false)
        w.title = "Snip"
        w.minSize = NSSize(width: 760, height: 480)
        w.isReleasedWhenClosed = false
        w.toolbarStyle = .unified
        super.init(window: w)
        w.delegate = self
        let toolbar = NSToolbar(identifier: "SnipEditor")
        toolbar.delegate = self
        toolbar.displayMode = .iconOnly
        toolbar.allowsUserCustomization = false
        w.toolbar = toolbar
        buildContent(app: app)
        w.center()
        w.setFrameAutosaveName("SnipEditor")
        showStart()
    }

    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    // MARK: layout

    private func buildContent(app: AppDelegate) {
        guard let window else { return }
        window.contentView = content
        startView = StartView(app: app)
        zoomBar = ZoomBar(target: self, zoomOut: #selector(snipZoomOut(_:)), zoomIn: #selector(snipZoomIn(_:)),
                          fit: #selector(snipZoomToFit(_:)))
        for v in [startView!, palette, sizePill, zoomBar!, toast] as [NSView] {
            v.translatesAutoresizingMaskIntoConstraints = false
            content.addSubview(v)
        }
        NSLayoutConstraint.activate([
            startView.leadingAnchor.constraint(equalTo: content.leadingAnchor),
            startView.trailingAnchor.constraint(equalTo: content.trailingAnchor),
            startView.topAnchor.constraint(equalTo: content.topAnchor),
            startView.bottomAnchor.constraint(equalTo: content.bottomAnchor),
            palette.centerXAnchor.constraint(equalTo: content.centerXAnchor),
            palette.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -20),
            palette.leadingAnchor.constraint(greaterThanOrEqualTo: sizePill.trailingAnchor, constant: 12),
            sizePill.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 18),
            sizePill.centerYAnchor.constraint(equalTo: palette.centerYAnchor),
            zoomBar.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -18),
            zoomBar.centerYAnchor.constraint(equalTo: palette.centerYAnchor),
            zoomBar.leadingAnchor.constraint(greaterThanOrEqualTo: palette.trailingAnchor, constant: 12),
            toast.centerXAnchor.constraint(equalTo: content.centerXAnchor),
            toast.topAnchor.constraint(equalTo: content.topAnchor, constant: 14),
        ])
        toast.alphaValue = 0
        palette.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)

        palette.onColor = { [weak self] c in self?.canvas?.setColor(c) }
        palette.onSize = { [weak self] s in self?.canvas?.setSize(s) }
        palette.onFill = { [weak self] f in self?.canvas?.setFill(f) }
        palette.onEraseAll = { [weak self] in self?.canvas?.eraseAll() }
        palette.onCrop = { [weak self] action in
            guard let c = self?.canvas else { return }
            switch action {
            case "done": c.applyCrop()
            case "reset": c.resetCrop()
            default: c.cancelCrop()
            }
        }
    }

    private func showStart() {
        startView.isHidden = false
        for v in [palette, sizePill, zoomBar!] as [NSView] { v.isHidden = true }
    }

    func setImage(_ image: CGImage, savedURL url: URL?) {
        flush()
        let old = canvas
        old?.removeFromSuperview()
        let c = CanvasView(image: image)
        if let old {
            c.colors = old.colors
            c.sizes = old.sizes
            c.fills = old.fills
        }
        c.delegate = self
        c.translatesAutoresizingMaskIntoConstraints = false
        content.addSubview(c, positioned: .below, relativeTo: palette)
        NSLayoutConstraint.activate([
            c.leadingAnchor.constraint(equalTo: content.leadingAnchor),
            c.trailingAnchor.constraint(equalTo: content.trailingAnchor),
            c.topAnchor.constraint(equalTo: content.topAnchor),
            c.bottomAnchor.constraint(equalTo: content.bottomAnchor),
        ])
        canvas = c
        savedURL = url
        copiedIndex = 0
        startView.isHidden = true
        for v in [palette, sizePill, zoomBar!] as [NSView] { v.isHidden = false }
        content.layoutSubtreeIfNeeded()
        c.zoomToFit()
        canvasToolChanged()
        canvasChanged()
        window?.title = url?.deletingPathExtension().lastPathComponent ?? "Snip"
        window?.makeFirstResponder(c)
    }

    func modeChanged() {
        modeItem?.image = symbol(Settings.shared.mode.symbol)
        modeItem?.menu = modeMenu()
    }

    // MARK: canvas delegate

    func canvasChanged() {
        guard let c = canvas else { return }
        let s = c.tool == .crop ? c.cropDraft.size : c.doc.crop.size
        sizePill.text = "\(Int(s.width)) × \(Int(s.height)) px"
        palette.update(tool: c.tool, color: c.color, size: c.size, fill: c.fill, crop: c.cropDraft.size)
        window?.isDocumentEdited = c.isDirty && savedURL == nil
        scheduleAutoCopy()
    }

    func canvasToolChanged() {
        guard let c = canvas else { return }
        toolsGroup?.selectedIndex = c.tool.rawValue
        palette.update(tool: c.tool, color: c.color, size: c.size, fill: c.fill, crop: c.cropDraft.size)
        canvasChanged()
    }

    func canvasZoomChanged() {
        if let c = canvas { zoomBar.set(percent: c.zoomPercent) }
    }

    /// Keeps the clipboard up to date with the marked-up snip, like the Snipping Tool.
    private func scheduleAutoCopy() {
        guard Settings.shared.autoCopy, let c = canvas, c.index != copiedIndex else { return }
        copyGeneration += 1
        let generation = copyGeneration
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .milliseconds(600))
            guard let self, generation == self.copyGeneration, let c = self.canvas, !c.isEditingText,
                  let img = Renderer.render(base: c.base, doc: c.doc) else { return }
            copyToPasteboard(img)
            self.copiedIndex = c.index
        }
    }

    func showToast(_ text: String) {
        toast.text = text
        toastGeneration += 1
        let generation = toastGeneration
        fadeToast(to: 1, duration: 0.18)
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .seconds(1.8))
            guard let self, generation == self.toastGeneration else { return }
            self.fadeToast(to: 0, duration: 0.35)
        }
    }

    private func fadeToast(to alpha: CGFloat, duration: TimeInterval) {
        NSAnimationContext.runAnimationGroup({ ctx in
            ctx.duration = duration
            toast.animator().alphaValue = alpha
        }, completionHandler: nil)
    }

    // MARK: toolbar

    func toolbarDefaultItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        [.newSnip, .mode, .flexibleSpace, .tools, .flexibleSpace, .history, .ocr, .copySnip, .save, .share]
    }

    func toolbarAllowedItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        toolbarDefaultItemIdentifiers(toolbar)
    }

    func toolbar(_ toolbar: NSToolbar, itemForItemIdentifier id: NSToolbarItem.Identifier,
                 willBeInsertedIntoToolbar flag: Bool) -> NSToolbarItem? {
        switch id {
        case .newSnip:
            return button(id, "New Snip", "plus", "New Snip (⌘⇧2)", #selector(newSnip(_:)))
        case .mode:
            let item = NSMenuToolbarItem(itemIdentifier: id)
            item.image = symbol(Settings.shared.mode.symbol)
            item.label = "Mode"
            item.toolTip = "Snip mode"
            item.menu = modeMenu()
            item.showsIndicator = true
            modeItem = item
            return item
        case .tools:
            let group = NSToolbarItemGroup(itemIdentifier: id, images: Tool.allCases.map { symbol($0.symbol) },
                                           selectionMode: .selectOne, labels: Tool.allCases.map(\.title),
                                           target: self, action: #selector(toolPicked(_:)))
            group.label = "Tools"
            group.controlRepresentation = .expanded
            for (i, sub) in group.subitems.enumerated() {
                if let t = Tool(rawValue: i) { sub.toolTip = "\(t.title) (\(t.key.uppercased()))" }
            }
            group.selectedIndex = canvas?.tool.rawValue ?? 0
            toolsGroup = group
            return group
        case .history:
            let group = NSToolbarItemGroup(itemIdentifier: id,
                                           images: [symbol("arrow.uturn.backward"), symbol("arrow.uturn.forward")],
                                           selectionMode: .momentary, labels: ["Undo", "Redo"],
                                           target: self, action: #selector(historyPicked(_:)))
            group.label = "History"
            group.subitems.first?.toolTip = "Undo (⌘Z)"
            group.subitems.last?.toolTip = "Redo (⇧⌘Z)"
            return group
        case .ocr:
            return button(id, "Extract Text", "text.viewfinder", "Copy the text in this snip (⌘T)", #selector(extractText(_:)))
        case .copySnip:
            return button(id, "Copy", "doc.on.doc", "Copy (⌘C)", #selector(copy(_:)))
        case .save:
            return button(id, "Save", "square.and.arrow.down", "Save As (⌘S)", #selector(saveSnipAs(_:)))
        case .share:
            let item = NSSharingServicePickerToolbarItem(itemIdentifier: id)
            item.delegate = self
            item.toolTip = "Share"
            return item
        default:
            return nil
        }
    }

    private func button(_ id: NSToolbarItem.Identifier, _ label: String, _ image: String, _ tip: String,
                        _ action: Selector) -> NSToolbarItem {
        let item = NSToolbarItem(itemIdentifier: id)
        item.image = symbol(image)
        item.label = label
        item.toolTip = tip
        item.target = self
        item.action = action
        item.isBordered = true
        return item
    }

    private func modeMenu() -> NSMenu {
        let menu = NSMenu()
        for m in SnipMode.allCases {
            let item = NSMenuItem(title: m.title, action: #selector(modePicked(_:)), keyEquivalent: "")
            item.target = self
            item.image = symbol(m.symbol)
            item.representedObject = m.rawValue
            item.state = m == Settings.shared.mode ? .on : .off
            menu.addItem(item)
        }
        return menu
    }

    func items(for pickerToolbarItem: NSSharingServicePickerToolbarItem) -> [Any] {
        guard let img = canvas?.rendered() else { return [] }
        return [NSImage(cgImage: img, size: .zero)]
    }

    @objc private func toolPicked(_ sender: NSToolbarItemGroup) {
        if let t = Tool(rawValue: sender.selectedIndex) { canvas?.tool = t }
    }

    @objc private func historyPicked(_ sender: NSToolbarItemGroup) {
        if sender.selectedIndex == 0 { snipUndo(nil) } else { snipRedo(nil) }
    }

    @objc private func modePicked(_ sender: NSMenuItem) {
        guard let raw = sender.representedObject as? String, let m = SnipMode(rawValue: raw) else { return }
        app?.setMode(m)
    }

    // MARK: actions

    @objc func newSnip(_ sender: Any?) { app?.startSnip(delay: 0) }

    @objc func pickToolFromMenu(_ sender: NSMenuItem) {
        if let t = Tool(rawValue: sender.tag) { canvas?.tool = t }
    }

    @objc func snipUndo(_ sender: Any?) { canvas?.undo() }
    @objc func snipRedo(_ sender: Any?) { canvas?.redo() }
    @objc func snipZoomIn(_ sender: Any?) { canvas?.zoomStep(1.25) }
    @objc func snipZoomOut(_ sender: Any?) { canvas?.zoomStep(0.8) }
    @objc func snipZoomToFit(_ sender: Any?) { canvas?.zoomToFit() }
    @objc func snipActualSize(_ sender: Any?) { canvas?.setZoomPercent(100) }

    @objc func copy(_ sender: Any?) {
        guard let c = canvas, let img = c.rendered() else { return }
        copyToPasteboard(img)
        copiedIndex = c.index
        showToast("Copied to clipboard")
    }

    @objc func saveSnipAs(_ sender: Any?) { _ = runSavePanel(modal: false) }

    @discardableResult
    private func runSavePanel(modal: Bool) -> Bool {
        guard let c = canvas, let window else { return false }
        c.commitText()
        let panel = NSSavePanel()
        panel.allowedContentTypes = [.png, .jpeg, .heic, .tiff]
        panel.nameFieldStringValue = savedURL?.lastPathComponent ?? snipFileName()
        panel.directoryURL = savedURL?.deletingLastPathComponent() ?? Settings.shared.saveDir
        panel.isExtensionHidden = false
        panel.canSelectHiddenExtension = true
        let write: (URL) -> Bool = { [weak self] url in
            guard let self, let c = self.canvas, let img = c.rendered(),
                  let data = encodeImage(img, as: imageType(for: url)) else { return false }
            do {
                try data.write(to: url)
            } catch {
                NSAlert(error: error).runModal()
                return false
            }
            c.savedIndex = c.index
            self.savedURL = url
            self.window?.title = url.deletingPathExtension().lastPathComponent
            self.window?.isDocumentEdited = false
            self.showToast("Saved")
            return true
        }
        if modal {
            guard panel.runModal() == .OK, let url = panel.url else { return false }
            return write(url)
        }
        panel.beginSheetModal(for: window) { response in
            if response == .OK, let url = panel.url { _ = write(url) }
        }
        return false
    }

    /// Writes edits back to the file the snip came from (auto-save or Save As).
    func flush() {
        guard let c = canvas, let url = savedURL, c.isDirty, let img = c.rendered(),
              let data = encodeImage(img, as: imageType(for: url)) else { return }
        if (try? data.write(to: url)) != nil { c.savedIndex = c.index }
    }

    @objc func extractText(_ sender: Any?) {
        guard let img = canvas?.rendered() else { return }
        showToast("Reading text…")
        Task { @MainActor [weak self] in
            let text = await Task.detached(priority: .userInitiated) { Self.recognizeText(in: img) }.value
            self?.showText(text)
        }
    }

    nonisolated private static func recognizeText(in image: CGImage) -> String {
        let request = VNRecognizeTextRequest()
        request.recognitionLevel = .accurate
        request.usesLanguageCorrection = true
        request.automaticallyDetectsLanguage = true
        try? VNImageRequestHandler(cgImage: image).perform([request])
        return (request.results ?? []).compactMap { $0.topCandidates(1).first?.string }.joined(separator: "\n")
    }

    private func showText(_ text: String) {
        guard let window else { return }
        let alert = NSAlert()
        if text.isEmpty {
            alert.messageText = "No text found"
            alert.informativeText = "Snip couldn't find any text in this image."
            alert.beginSheetModal(for: window)
            return
        }
        alert.messageText = "Text in this snip"
        alert.informativeText = "You can edit it before copying."
        let scroll = NSScrollView(frame: NSRect(x: 0, y: 0, width: 460, height: 260))
        scroll.hasVerticalScroller = true
        scroll.borderType = .bezelBorder
        let tv = NSTextView(frame: scroll.bounds)
        tv.autoresizingMask = [.width]
        tv.font = .systemFont(ofSize: 13)
        tv.string = text
        tv.isRichText = false
        scroll.documentView = tv
        alert.accessoryView = scroll
        alert.addButton(withTitle: "Copy Text")
        alert.addButton(withTitle: "Done")
        alert.beginSheetModal(for: window) { [weak self] response in
            guard response == .alertFirstButtonReturn else { return }
            let pb = NSPasteboard.general
            pb.clearContents()
            pb.setString(tv.string, forType: .string)
            self?.showToast("Text copied")
        }
    }

    @objc func printSnip(_ sender: Any?) {
        guard let img = canvas?.rendered(), let window else { return }
        let view = NSImageView(frame: NSRect(x: 0, y: 0, width: img.width, height: img.height))
        view.image = NSImage(cgImage: img, size: .zero)
        view.imageScaling = .scaleProportionallyUpOrDown
        let info = (NSPrintInfo.shared.copy() as? NSPrintInfo) ?? NSPrintInfo()
        info.horizontalPagination = .fit
        info.verticalPagination = .fit
        info.isHorizontallyCentered = true
        info.isVerticallyCentered = true
        NSPrintOperation(view: view, printInfo: info).runModal(for: window, delegate: nil, didRun: nil, contextInfo: nil)
    }

    func validateMenuItem(_ item: NSMenuItem) -> Bool {
        switch item.action {
        case #selector(snipUndo(_:)): return canvas?.canUndo ?? false
        case #selector(snipRedo(_:)): return canvas?.canRedo ?? false
        case #selector(newSnip(_:)), #selector(modePicked(_:)): return true
        default: return canvas != nil
        }
    }

    // MARK: window

    func windowShouldClose(_ sender: NSWindow) -> Bool {
        guard let c = canvas else { return true }
        c.commitText()
        if savedURL != nil {
            flush()
            return true
        }
        guard c.isDirty, !c.doc.marks.isEmpty || c.doc.crop.size != c.base.size else { return true }
        let alert = NSAlert()
        alert.messageText = "Save your changes to this snip?"
        alert.informativeText = Settings.shared.autoCopy
            ? "The marked-up snip is on the clipboard, but it isn't saved to a file."
            : "Your changes will be lost if you don't save them."
        alert.addButton(withTitle: "Save…")
        alert.addButton(withTitle: "Don't Save")
        alert.addButton(withTitle: "Cancel")
        switch alert.runModal() {
        case .alertFirstButtonReturn: return runSavePanel(modal: true)
        case .alertSecondButtonReturn: return true
        default: return false
        }
    }

    func windowWillClose(_ notification: Notification) { app?.editorClosed() }
}
