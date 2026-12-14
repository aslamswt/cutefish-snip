import AppKit

enum Tool: Int, CaseIterable {
    case pen, highlighter, eraser, line, arrow, rect, ellipse, text, pixelate, crop

    var title: String {
        ["Pen", "Highlighter", "Eraser", "Line", "Arrow", "Rectangle", "Ellipse", "Text", "Redact", "Crop"][rawValue]
    }

    var symbol: String {
        ["pencil.tip", "highlighter", "eraser", "line.diagonal", "arrow.up.right", "rectangle", "circle",
         "textformat", "checkerboard.rectangle", "crop"][rawValue]
    }

    /// Single-key shortcut while the canvas has focus.
    var key: String { ["p", "h", "e", "l", "a", "r", "o", "t", "x", "c"][rawValue] }

    var hint: String {
        switch self {
        case .pen: return "Drag to draw  ·  hold ⇧ for a straight line"
        case .highlighter: return "Drag over text to highlight it"
        case .eraser: return "Click or drag over a mark to remove it"
        case .line, .arrow: return "Drag  ·  hold ⇧ to snap to 45°"
        case .rect: return "Drag  ·  hold ⇧ for a square"
        case .ellipse: return "Drag  ·  hold ⇧ for a circle"
        case .text: return "Click to type  ·  click text to edit it"
        case .pixelate: return "Drag over anything private to hide it"
        case .crop: return "Drag the handles  ·  Return to apply  ·  Esc to cancel"
        }
    }

    var usesColor: Bool { ![.eraser, .pixelate, .crop].contains(self) }
    var usesSize: Bool { ![.eraser, .crop].contains(self) }
    var canFill: Bool { self == .rect || self == .ellipse }

    var sizeRange: ClosedRange<Double> {
        switch self {
        case .text: return 10...120
        case .highlighter: return 6...60
        case .pixelate: return 4...48
        default: return 1...30
        }
    }

    var sizeLabel: String {
        switch self {
        case .text: return "Font"
        case .pixelate: return "Block"
        default: return "Size"
        }
    }

    var markKind: Mark.Kind {
        switch self {
        case .highlighter: return .highlighter
        case .line: return .line
        case .arrow: return .arrow
        case .rect: return .rect
        case .ellipse: return .ellipse
        case .text: return .text
        case .pixelate: return .pixelate
        default: return .pen
        }
    }
}

/// One annotation, in image pixel coordinates (top-left origin).
struct Mark {
    enum Kind { case pen, highlighter, line, arrow, rect, ellipse, text, pixelate }

    var kind: Kind
    var points: [CGPoint]
    var color: NSColor
    var width: CGFloat          // stroke width, font size or pixelate block size
    var filled = false
    var text = ""

    var rect: CGRect {
        guard let a = points.first, let b = points.last else { return .zero }
        return CGRect(x: min(a.x, b.x), y: min(a.y, b.y), width: abs(b.x - a.x), height: abs(b.y - a.y))
    }

    var font: NSFont { .systemFont(ofSize: width, weight: .semibold) }

    var bounds: CGRect {
        switch kind {
        case .text:
            let size = (text as NSString).size(withAttributes: [.font: font])
            return CGRect(origin: points.first ?? .zero, size: size)
        case .pen, .highlighter, .line, .arrow:
            let r = points.reduce(CGRect.null) { $0.union(CGRect(origin: $1, size: .zero)) }
            return r.insetBy(dx: -width * 2, dy: -width * 2)
        default:
            return rect
        }
    }

    func hit(_ p: CGPoint, tolerance t: CGFloat) -> Bool {
        switch kind {
        case .pen, .highlighter, .line, .arrow:
            let tol = t + width / 2
            if points.count == 1 { return hypot(p.x - points[0].x, p.y - points[0].y) <= tol }
            for i in 1..<points.count where segmentDistance(p, points[i - 1], points[i]) <= tol { return true }
            return false
        case .rect, .ellipse:
            let edge = t + width / 2
            guard rect.insetBy(dx: -edge, dy: -edge).contains(p) else { return false }
            if filled { return true }
            let inner = rect.insetBy(dx: edge, dy: edge)
            return inner.isEmpty || !inner.contains(p)
        case .text, .pixelate:
            return bounds.insetBy(dx: -t, dy: -t).contains(p)
        }
    }
}

func segmentDistance(_ p: CGPoint, _ a: CGPoint, _ b: CGPoint) -> CGFloat {
    let dx = b.x - a.x, dy = b.y - a.y
    let len2 = dx * dx + dy * dy
    var t = len2 > 0 ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / len2 : 0
    t = max(0, min(1, t))
    return hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy))
}

/// One immutable editing state; the undo history is a list of these.
struct Doc {
    var marks: [Mark] = []
    var crop: CGRect
}

enum Renderer {
    /// Draws a mark into a context whose y axis points down, in image coordinates.
    static func draw(_ m: Mark, base: CGImage, in ctx: CGContext) {
        ctx.saveGState()
        defer { ctx.restoreGState() }
        ctx.setLineCap(.round)
        ctx.setLineJoin(.round)
        ctx.setStrokeColor(m.color.cgColor)
        ctx.setFillColor(m.color.cgColor)
        ctx.setLineWidth(m.width)

        switch m.kind {
        case .pen, .highlighter:
            if m.kind == .highlighter {
                ctx.setBlendMode(.multiply)
                ctx.setLineCap(.square)
            }
            if m.points.count == 1 {
                let p = m.points[0]
                ctx.fillEllipse(in: CGRect(x: p.x - m.width / 2, y: p.y - m.width / 2, width: m.width, height: m.width))
            } else {
                ctx.addPath(smoothPath(m.points))
                ctx.strokePath()
            }
        case .line:
            guard let a = m.points.first, let b = m.points.last else { return }
            ctx.move(to: a)
            ctx.addLine(to: b)
            ctx.strokePath()
        case .arrow:
            guard let a = m.points.first, let b = m.points.last, a != b else { return }
            let angle = atan2(b.y - a.y, b.x - a.x)
            let head = max(m.width * 3.5, 12)
            let spread = CGFloat.pi / 7
            let neck = CGPoint(x: b.x - cos(angle) * head * 0.8, y: b.y - sin(angle) * head * 0.8)
            ctx.move(to: a)
            ctx.addLine(to: neck)
            ctx.strokePath()
            ctx.move(to: b)
            ctx.addLine(to: CGPoint(x: b.x - cos(angle - spread) * head, y: b.y - sin(angle - spread) * head))
            ctx.addLine(to: CGPoint(x: b.x - cos(angle + spread) * head, y: b.y - sin(angle + spread) * head))
            ctx.closePath()
            ctx.fillPath()
        case .rect:
            if m.filled { ctx.fill(m.rect) } else { ctx.stroke(m.rect) }
        case .ellipse:
            if m.filled { ctx.fillEllipse(in: m.rect) } else { ctx.strokeEllipse(in: m.rect) }
        case .text:
            NSGraphicsContext.saveGraphicsState()
            NSGraphicsContext.current = NSGraphicsContext(cgContext: ctx, flipped: true)
            (m.text as NSString).draw(at: m.points.first ?? .zero,
                                      withAttributes: [.font: m.font, .foregroundColor: m.color])
            NSGraphicsContext.restoreGraphicsState()
        case .pixelate:
            pixelate(m.rect, block: m.width, base: base, ctx: ctx)
        }
    }

    static func smoothPath(_ pts: [CGPoint]) -> CGPath {
        let p = CGMutablePath()
        guard let first = pts.first else { return p }
        p.move(to: first)
        if pts.count < 3 {
            for q in pts.dropFirst() { p.addLine(to: q) }
            return p
        }
        for i in 1..<(pts.count - 1) {
            let mid = CGPoint(x: (pts[i].x + pts[i + 1].x) / 2, y: (pts[i].y + pts[i + 1].y) / 2)
            p.addQuadCurve(to: mid, control: pts[i])
        }
        p.addLine(to: pts[pts.count - 1])
        return p
    }

    static func pixelate(_ rect: CGRect, block: CGFloat, base: CGImage, ctx: CGContext) {
        let r = rect.integral.intersection(CGRect(origin: .zero, size: base.size))
        guard r.width >= 1, r.height >= 1, let sub = base.cropping(to: r) else { return }
        let b = max(2, block)
        let w = max(1, Int((r.width / b).rounded(.up))), h = max(1, Int((r.height / b).rounded(.up)))
        guard let small = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: 0,
                                    space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                    bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return }
        small.interpolationQuality = .medium
        small.draw(sub, in: CGRect(x: 0, y: 0, width: w, height: h))
        guard let tiny = small.makeImage() else { return }
        ctx.interpolationQuality = .none
        drawUpright(tiny, in: r, ctx)
    }

    /// The finished snip: the crop of the base image with every mark on top.
    static func render(base: CGImage, doc: Doc) -> CGImage? {
        let c = doc.crop.integral
        guard c.width >= 1, c.height >= 1, let ctx = makeContext(c.size) else { return nil }
        ctx.translateBy(x: -c.minX, y: -c.minY)
        drawUpright(base, in: CGRect(origin: .zero, size: base.size), ctx)
        for m in doc.marks { draw(m, base: base, in: ctx) }
        return ctx.makeImage()
    }
}
