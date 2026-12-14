import AppKit
import UniformTypeIdentifiers

extension NSScreen {
    var displayID: CGDirectDisplayID {
        (deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber)?.uint32Value ?? 0
    }
}

extension CGImage {
    var size: CGSize { CGSize(width: width, height: height) }
}

extension CGPoint {
    func clamped(to r: CGRect) -> CGPoint {
        CGPoint(x: min(max(x, r.minX), r.maxX), y: min(max(y, r.minY), r.maxY))
    }
}

extension NSColor {
    func isClose(to other: NSColor) -> Bool {
        guard let a = usingColorSpace(.sRGB), let b = other.usingColorSpace(.sRGB) else { return false }
        return abs(a.redComponent - b.redComponent) < 0.01
            && abs(a.greenComponent - b.greenComponent) < 0.01
            && abs(a.blueComponent - b.blueComponent) < 0.01
    }
}

func symbol(_ name: String, _ size: CGFloat = 15, weight: NSFont.Weight = .regular) -> NSImage {
    let img = NSImage(systemSymbolName: name, accessibilityDescription: nil)
        ?? NSImage(systemSymbolName: "questionmark", accessibilityDescription: nil)!
    return img.withSymbolConfiguration(.init(pointSize: size, weight: weight)) ?? img
}

/// Draws `image` upright into `rect` of a context whose y axis points down.
func drawUpright(_ image: CGImage, in rect: CGRect, _ ctx: CGContext) {
    ctx.saveGState()
    ctx.translateBy(x: 0, y: rect.minY + rect.maxY)
    ctx.scaleBy(x: 1, y: -1)
    ctx.draw(image, in: rect)
    ctx.restoreGState()
}

/// An sRGB bitmap context with a top-left origin and y pointing down.
func makeContext(_ size: CGSize) -> CGContext? {
    let w = max(1, Int(size.width.rounded())), h = max(1, Int(size.height.rounded()))
    guard let ctx = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: 0,
                              space: CGColorSpace(name: CGColorSpace.sRGB)!,
                              bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return nil }
    ctx.translateBy(x: 0, y: CGFloat(h))
    ctx.scaleBy(x: 1, y: -1)
    return ctx
}

func flatten(_ img: CGImage) -> CGImage {
    guard let ctx = makeContext(img.size) else { return img }
    let r = CGRect(origin: .zero, size: img.size)
    ctx.setFillColor(CGColor.white)
    ctx.fill(r)
    drawUpright(img, in: r, ctx)
    return ctx.makeImage() ?? img
}

func imageType(for url: URL) -> UTType {
    switch url.pathExtension.lowercased() {
    case "jpg", "jpeg": return .jpeg
    case "heic": return .heic
    case "tif", "tiff": return .tiff
    default: return .png
    }
}

func encodeImage(_ image: CGImage, as type: UTType) -> Data? {
    let img = (type == .jpeg || type == .heic) ? flatten(image) : image
    let data = NSMutableData()
    guard let dest = CGImageDestinationCreateWithData(data, type.identifier as CFString, 1, nil) else { return nil }
    var props: [CFString: Any] = [:]
    if type == .jpeg || type == .heic { props[kCGImageDestinationLossyCompressionQuality] = 0.92 }
    CGImageDestinationAddImage(dest, img, props as CFDictionary)
    return CGImageDestinationFinalize(dest) ? data as Data : nil
}

func copyToPasteboard(_ image: CGImage) {
    let pb = NSPasteboard.general
    pb.clearContents()
    let rep = NSBitmapImageRep(cgImage: image)
    pb.declareTypes([.png, .tiff], owner: nil)
    if let png = rep.representation(using: .png, properties: [:]) { pb.setData(png, forType: .png) }
    if let tiff = rep.tiffRepresentation { pb.setData(tiff, forType: .tiff) }
}

func loadImage(_ url: URL) -> CGImage? {
    guard let src = CGImageSourceCreateWithURL(url as CFURL, nil) else { return nil }
    return CGImageSourceCreateImageAtIndex(src, 0, nil)
}

func snipFileName(_ suffix: String = "") -> String {
    let f = DateFormatter()
    f.dateFormat = "yyyy-MM-dd 'at' HH.mm.ss"
    return "Snip \(f.string(from: Date()))\(suffix).png"
}

/// Saves a new snip into the save folder under a unique name.
func saveSnip(_ image: CGImage) throws -> URL {
    let dir = Settings.shared.saveDir
    try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
    var url = dir.appendingPathComponent(snipFileName())
    var n = 2
    while FileManager.default.fileExists(atPath: url.path) {
        url = dir.appendingPathComponent(snipFileName(" (\(n))"))
        n += 1
    }
    guard let data = encodeImage(image, as: .png) else { throw CocoaError(.fileWriteUnknown) }
    try data.write(to: url)
    return url
}
