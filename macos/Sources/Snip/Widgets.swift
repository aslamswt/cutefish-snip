import AppKit

@MainActor private func pin(_ v: NSView, in parent: NSView, insets: NSEdgeInsets = NSEdgeInsets()) {
    v.translatesAutoresizingMaskIntoConstraints = false
    parent.addSubview(v)
    NSLayoutConstraint.activate([
        v.leadingAnchor.constraint(equalTo: parent.leadingAnchor, constant: insets.left),
        v.trailingAnchor.constraint(equalTo: parent.trailingAnchor, constant: -insets.right),
        v.topAnchor.constraint(equalTo: parent.topAnchor, constant: insets.top),
        v.bottomAnchor.constraint(equalTo: parent.bottomAnchor, constant: -insets.bottom),
    ])
}

@MainActor private func hstack(_ views: [NSView], spacing: CGFloat = 8) -> NSStackView {
    let s = NSStackView(views: views)
    s.orientation = .horizontal
    s.alignment = .centerY
    s.spacing = spacing
    return s
}

@MainActor private func divider() -> NSView {
    let v = NSBox()
    v.boxType = .separator
    v.translatesAutoresizingMaskIntoConstraints = false
    v.heightAnchor.constraint(equalToConstant: 22).isActive = true
    v.widthAnchor.constraint(equalToConstant: 1).isActive = true
    return v
}

/// The window's background behind the snip.
final class BackgroundView: NSView {
    static let color = NSColor(name: nil) { appearance in
        appearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
            ? NSColor(white: 0.12, alpha: 1)
            : NSColor(srgbRed: 0.925, green: 0.925, blue: 0.937, alpha: 1)
    }

    override func draw(_ dirtyRect: NSRect) {
        Self.color.setFill()
        dirtyRect.fill()
    }
}

/// A frosted, rounded floating panel.
class GlassView: NSVisualEffectView {
    var radius: CGFloat?

    init(radius: CGFloat? = nil) {
        self.radius = radius
        super.init(frame: .zero)
        material = .popover
        blendingMode = .withinWindow
        state = .active
        wantsLayer = true
        layer?.masksToBounds = true
        layer?.borderWidth = 0.5
    }

    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    override func layout() {
        super.layout()
        layer?.cornerRadius = radius ?? bounds.height / 2
    }

    override func updateLayer() {
        super.updateLayer()
        layer?.borderColor = NSColor.separatorColor.cgColor
    }
}

final class SwatchButton: NSButton {
    let swatch: NSColor
    var selected = false { didSet { needsDisplay = true } }

    init(color: NSColor) {
        swatch = color
        super.init(frame: NSRect(x: 0, y: 0, width: 24, height: 24))
        isBordered = false
        title = ""
        translatesAutoresizingMaskIntoConstraints = false
        widthAnchor.constraint(equalToConstant: 24).isActive = true
        heightAnchor.constraint(equalToConstant: 24).isActive = true
    }

    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    override func draw(_ dirtyRect: NSRect) {
        if selected {
            let ring = NSBezierPath(ovalIn: bounds.insetBy(dx: 1, dy: 1))
            ring.lineWidth = 2
            NSColor.controlAccentColor.setStroke()
            ring.stroke()
        }
        let dot = NSBezierPath(ovalIn: bounds.insetBy(dx: selected ? 5 : 3.5, dy: selected ? 5 : 3.5))
        swatch.setFill()
        dot.fill()
        NSColor.black.withAlphaComponent(0.18).setStroke()
        dot.lineWidth = 0.5
        dot.stroke()
    }
}

/// Floating tool options at the bottom of the editor.
final class Palette: GlassView {
    static let colors: [NSColor] = [
        NSColor(srgbRed: 0.00, green: 0.00, blue: 0.00, alpha: 1),
        NSColor(srgbRed: 1.00, green: 1.00, blue: 1.00, alpha: 1),
        NSColor(srgbRed: 0.91, green: 0.07, blue: 0.14, alpha: 1),
        NSColor(srgbRed: 1.00, green: 0.55, blue: 0.00, alpha: 1),
        NSColor(srgbRed: 1.00, green: 0.85, blue: 0.00, alpha: 1),
        NSColor(srgbRed: 0.09, green: 0.78, blue: 0.05, alpha: 1),
        NSColor(srgbRed: 0.00, green: 0.47, blue: 0.83, alpha: 1),
        NSColor(srgbRed: 0.56, green: 0.27, blue: 0.68, alpha: 1),
        NSColor(srgbRed: 0.89, green: 0.00, blue: 0.55, alpha: 1),
    ]

    var onColor: ((NSColor) -> Void)?
    var onSize: ((CGFloat) -> Void)?
    var onFill: ((Bool) -> Void)?
    var onCrop: ((String) -> Void)?
    var onEraseAll: (() -> Void)?

    private var swatches: [SwatchButton] = []
    private let well = NSColorWell(style: .minimal)
    private let sizeLabel = NSTextField(labelWithString: "Size")
    private let slider = NSSlider(value: 4, minValue: 1, maxValue: 30, target: nil, action: nil)
    private let sizeValue = NSTextField(labelWithString: "4")
    private let fillBox = NSButton(checkboxWithTitle: "Fill", target: nil, action: nil)
    private let hint = NSTextField(labelWithString: "")
    private let cropSize = NSTextField(labelWithString: "")
    private var colorGroup = NSStackView()
    private var sizeGroup = NSStackView()
    private var cropGroup = NSStackView()
    private var eraseGroup = NSStackView()
    private let divider1 = divider()
    private let divider2 = divider()

    init() {
        super.init(radius: 16)
        for c in Self.colors {
            let s = SwatchButton(color: c)
            s.target = self
            s.action = #selector(swatchClicked(_:))
            swatches.append(s)
        }
        well.target = self
        well.action = #selector(wellChanged)
        well.toolTip = "More colors"
        colorGroup = hstack(swatches + [well], spacing: 2)

        sizeLabel.textColor = .secondaryLabelColor
        sizeLabel.font = .systemFont(ofSize: 12)
        slider.target = self
        slider.action = #selector(sliderChanged)
        slider.controlSize = .small
        slider.translatesAutoresizingMaskIntoConstraints = false
        slider.widthAnchor.constraint(equalToConstant: 130).isActive = true
        sizeValue.font = .monospacedDigitSystemFont(ofSize: 12, weight: .regular)
        sizeValue.alignment = .right
        sizeValue.translatesAutoresizingMaskIntoConstraints = false
        sizeValue.widthAnchor.constraint(equalToConstant: 26).isActive = true
        fillBox.target = self
        fillBox.action = #selector(fillChanged)
        sizeGroup = hstack([sizeLabel, slider, sizeValue, fillBox])

        cropSize.font = .monospacedDigitSystemFont(ofSize: 12, weight: .regular)
        cropSize.textColor = .secondaryLabelColor
        let reset = NSButton(title: "Reset", target: self, action: #selector(cropClicked(_:)))
        reset.identifier = NSUserInterfaceItemIdentifier("reset")
        let cancel = NSButton(title: "Cancel", target: self, action: #selector(cropClicked(_:)))
        cancel.identifier = NSUserInterfaceItemIdentifier("cancel")
        let done = NSButton(title: "Done", target: self, action: #selector(cropClicked(_:)))
        done.identifier = NSUserInterfaceItemIdentifier("done")
        done.bezelColor = .controlAccentColor
        done.keyEquivalent = "\r"
        cropGroup = hstack([cropSize, reset, cancel, done])

        let eraseAll = NSButton(title: "Erase All Marks", target: self, action: #selector(eraseAllClicked))
        eraseGroup = hstack([eraseAll])

        hint.textColor = .secondaryLabelColor
        hint.font = .systemFont(ofSize: 12)
        hint.lineBreakMode = .byTruncatingTail

        let row = hstack([colorGroup, divider1, sizeGroup, eraseGroup, cropGroup, divider2, hint], spacing: 12)
        row.edgeInsets = NSEdgeInsets(top: 8, left: 14, bottom: 8, right: 16)
        pin(row, in: self)
    }

    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    func update(tool: Tool, color: NSColor, size: CGFloat, fill: Bool, crop: CGSize?) {
        colorGroup.isHidden = !tool.usesColor
        sizeGroup.isHidden = !tool.usesSize
        divider1.isHidden = !(tool.usesColor && tool.usesSize)
        fillBox.isHidden = !tool.canFill
        eraseGroup.isHidden = tool != .eraser
        cropGroup.isHidden = tool != .crop
        hint.stringValue = tool.hint
        for s in swatches { s.selected = s.swatch.isClose(to: color) }
        well.color = color
        slider.minValue = tool.sizeRange.lowerBound
        slider.maxValue = tool.sizeRange.upperBound
        slider.doubleValue = Double(size)
        sizeLabel.stringValue = tool.sizeLabel
        sizeValue.stringValue = "\(Int(size.rounded()))"
        fillBox.state = fill ? .on : .off
        if let c = crop { cropSize.stringValue = "\(Int(c.width)) × \(Int(c.height)) px" }
    }

    @objc private func swatchClicked(_ sender: SwatchButton) { onColor?(sender.swatch) }
    @objc private func wellChanged() { onColor?(well.color.usingColorSpace(.sRGB) ?? well.color) }

    @objc private func sliderChanged() {
        sizeValue.stringValue = "\(Int(slider.doubleValue.rounded()))"
        onSize?(CGFloat(slider.doubleValue.rounded()))
    }

    @objc private func fillChanged() { onFill?(fillBox.state == .on) }
    @objc private func cropClicked(_ sender: NSButton) { onCrop?(sender.identifier?.rawValue ?? "") }
    @objc private func eraseAllClicked() { onEraseAll?() }
}

/// A small rounded label; clicks pass through.
final class Pill: GlassView {
    private let label = NSTextField(labelWithString: "")

    var text: String {
        get { label.stringValue }
        set { label.stringValue = newValue }
    }

    init(bold: Bool = false) {
        super.init()
        label.font = bold ? .systemFont(ofSize: 13, weight: .semibold) : .monospacedDigitSystemFont(ofSize: 12, weight: .regular)
        label.textColor = bold ? .labelColor : .secondaryLabelColor
        pin(label, in: self, insets: NSEdgeInsets(top: 5, left: 12, bottom: 5, right: 12))
    }

    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    override func hitTest(_ point: NSPoint) -> NSView? { nil }
}

/// − 54 % + ⤢ in the bottom-right corner.
final class ZoomBar: GlassView {
    private let label = NSTextField(labelWithString: "100%")

    init(target: AnyObject, zoomOut: Selector, zoomIn: Selector, fit: Selector) {
        super.init()
        func button(_ name: String, _ action: Selector, _ tip: String) -> NSButton {
            let b = NSButton(image: symbol(name, 12, weight: .semibold), target: target, action: action)
            b.isBordered = false
            b.toolTip = tip
            b.contentTintColor = .secondaryLabelColor
            return b
        }
        label.font = .monospacedDigitSystemFont(ofSize: 12, weight: .regular)
        label.textColor = .secondaryLabelColor
        label.alignment = .center
        label.translatesAutoresizingMaskIntoConstraints = false
        label.widthAnchor.constraint(equalToConstant: 44).isActive = true
        let row = hstack([button("minus", zoomOut, "Zoom Out (⌘−)"), label, button("plus", zoomIn, "Zoom In (⌘+)"),
                          button("arrow.up.left.and.arrow.down.right", fit, "Zoom to Fit (⌘0)")], spacing: 6)
        pin(row, in: self, insets: NSEdgeInsets(top: 4, left: 10, bottom: 4, right: 10))
    }

    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    func set(percent: Int) { label.stringValue = "\(percent)%" }
}

final class Keycap: NSView {
    init(_ text: String) {
        super.init(frame: .zero)
        let l = NSTextField(labelWithString: text)
        l.font = .systemFont(ofSize: 12, weight: .semibold)
        pin(l, in: self, insets: NSEdgeInsets(top: 2, left: 7, bottom: 2, right: 7))
    }

    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    override func draw(_ dirtyRect: NSRect) {
        let p = NSBezierPath(roundedRect: bounds.insetBy(dx: 0.5, dy: 0.5), xRadius: 5, yRadius: 5)
        NSColor.controlBackgroundColor.setFill()
        p.fill()
        NSColor.separatorColor.setStroke()
        p.stroke()
    }
}

/// A borderless button with its icon centred above its label.
class IconLabelButton: NSButton {
    let iconView = NSImageView()
    let textLabel = NSTextField(labelWithString: "")

    init(title: String, image: NSImage, spacing: CGFloat = 5) {
        super.init(frame: .zero)
        self.title = ""
        isBordered = false
        iconView.image = image
        iconView.imageScaling = .scaleNone
        textLabel.stringValue = title
        textLabel.alignment = .center
        let stack = NSStackView(views: [iconView, textLabel])
        stack.orientation = .vertical
        stack.alignment = .centerX
        stack.spacing = spacing
        stack.translatesAutoresizingMaskIntoConstraints = false
        addSubview(stack)
        NSLayoutConstraint.activate([
            stack.centerXAnchor.constraint(equalTo: centerXAnchor),
            stack.centerYAnchor.constraint(equalTo: centerYAnchor),
        ])
    }

    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    /// Clicks on the icon or label belong to the button.
    override func hitTest(_ point: NSPoint) -> NSView? { frame.contains(point) ? self : nil }
}

final class TileButton: IconLabelButton {
    init(title: String, symbolName: String) {
        super.init(title: title, image: symbol(symbolName, 26), spacing: 10)
        iconView.contentTintColor = .controlAccentColor
        textLabel.font = .systemFont(ofSize: 12, weight: .medium)
        textLabel.textColor = .labelColor
        translatesAutoresizingMaskIntoConstraints = false
        widthAnchor.constraint(equalToConstant: 128).isActive = true
        heightAnchor.constraint(equalToConstant: 92).isActive = true
    }

    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    override func draw(_ dirtyRect: NSRect) {
        let p = NSBezierPath(roundedRect: bounds.insetBy(dx: 0.5, dy: 0.5), xRadius: 14, yRadius: 14)
        (isHighlighted ? NSColor.controlAccentColor.withAlphaComponent(0.15) : NSColor.controlBackgroundColor).setFill()
        p.fill()
        NSColor.separatorColor.setStroke()
        p.stroke()
    }
}

/// Shown when the editor has no image yet.
final class StartView: NSView {
    init(app: AppDelegate) {
        super.init(frame: .zero)
        let icon = NSImageView(image: AppIcon.image(size: 256))
        icon.translatesAutoresizingMaskIntoConstraints = false
        icon.widthAnchor.constraint(equalToConstant: 96).isActive = true
        icon.heightAnchor.constraint(equalToConstant: 96).isActive = true

        let title = NSTextField(labelWithString: "Snip anything on your screen")
        title.font = .systemFont(ofSize: 26, weight: .bold)
        let sub = NSTextField(labelWithString: "Capture an area, a window, any shape or the whole screen, then mark it up.")
        sub.font = .systemFont(ofSize: 13)
        sub.textColor = .secondaryLabelColor

        let press = NSTextField(labelWithString: "Press")
        let anywhere = NSTextField(labelWithString: "anywhere, or use ✂︎ in the menu bar")
        for l in [press, anywhere] {
            l.font = .systemFont(ofSize: 13)
            l.textColor = .secondaryLabelColor
        }
        let keys = hstack([press, Keycap("⌘"), Keycap("⇧"), Keycap("2"), anywhere], spacing: 5)

        var tiles: [NSView] = []
        for (i, m) in SnipMode.allCases.enumerated() {
            let t = TileButton(title: m.title, symbolName: m.symbol)
            t.tag = i
            t.target = app
            t.action = #selector(AppDelegate.snipFromTile(_:))
            tiles.append(t)
        }
        let tileRow = hstack(tiles, spacing: 12)

        let open = NSButton(title: "Open an Image…", target: app, action: #selector(AppDelegate.openImage(_:)))
        open.isBordered = false
        open.contentTintColor = .linkColor
        open.attributedTitle = NSAttributedString(string: "Open an Image…", attributes: [
            .font: NSFont.systemFont(ofSize: 13), .foregroundColor: NSColor.linkColor,
        ])

        let stack = NSStackView(views: [icon, title, sub, keys, tileRow, open])
        stack.orientation = .vertical
        stack.alignment = .centerX
        stack.spacing = 10
        stack.setCustomSpacing(18, after: icon)
        stack.setCustomSpacing(22, after: keys)
        stack.setCustomSpacing(20, after: tileRow)
        stack.translatesAutoresizingMaskIntoConstraints = false
        addSubview(stack)
        NSLayoutConstraint.activate([
            stack.centerXAnchor.constraint(equalTo: centerXAnchor),
            stack.centerYAnchor.constraint(equalTo: centerYAnchor, constant: -10),
        ])
    }

    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }
}
