// Xtrim PBR masters are transparent, tightly cropped, sRGB PNGs.
import AppKit
import ImageIO
import UniformTypeIdentifiers

let root = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent()
let mac = root.appendingPathComponent("platforms/macos/WgSense/Assets.xcassets")
let mobile = root.appendingPathComponent("platforms/ios")
let ios = mobile.appendingPathComponent("ios/Runner/Assets.xcassets")
let checking = CommandLine.arguments.contains("--check")

func master(_ theme: String) throws -> CGImage {
    let url = root.appendingPathComponent("branding/xtrim-\(theme).png")
    guard let source = CGImageSourceCreateWithURL(url as CFURL, nil),
          let image = CGImageSourceCreateImageAtIndex(source, 0, nil),
          image.width == 1024, image.height == 1024, image.alphaInfo == .last || image.alphaInfo == .premultipliedLast
    else { throw CocoaError(.fileReadCorruptFile, userInfo: [NSFilePathErrorKey: url.path]) }
    return image
}
let dark = try master("dark")

func bitmap(_ size: Int, opaque: Bool = false) -> CGContext {
    let alpha: CGImageAlphaInfo = opaque ? .noneSkipLast : .premultipliedLast
    return CGContext(data: nil, width: size, height: size, bitsPerComponent: 8,
                     bytesPerRow: size * 4, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                     bitmapInfo: alpha.rawValue)!
}

func render(_ image: CGImage, _ size: Int, opaque: Bool = false) -> CGImage {
    let context = bitmap(size, opaque: opaque)
    let bounds = CGRect(x: 0, y: 0, width: size, height: size)
    let inset = opaque ? 0 : bounds.width * 102 / 1254
    context.interpolationQuality = .high
    context.draw(image, in: bounds.insetBy(dx: inset, dy: inset))
    return context.makeImage()!
}
func png(_ image: CGImage) -> Data {
    let data = NSMutableData()
    let destination = CGImageDestinationCreateWithData(data, UTType.png.identifier as CFString, 1, nil)!
    CGImageDestinationAddImage(destination, image, nil)
    precondition(CGImageDestinationFinalize(destination), "PNG export failed")
    return data as Data
}

func persist(_ data: Data, at url: URL) throws {
    if checking {
        let actual = try? Data(contentsOf: url)
        // PNG compression and subpixel edge coverage can vary across macOS SDKs.
        // Compare decoded pixels, allowing <1 channel level of average variation.
        let matches = url.pathExtension == "png"
            ? actual.map { samePixels($0, data) } ?? false
            : actual == data
        guard matches else {
            throw NSError(domain: "WgSenseBrand", code: 1,
                          userInfo: [NSLocalizedDescriptionKey: "Stale or missing brand asset: \(url.lastPathComponent). Regenerate all sizes."])
        }
    } else {
        try data.write(to: url, options: .atomic)
    }
}

func samePixels(_ actual: Data, _ expected: Data) -> Bool {
    func decode(_ data: Data) -> CGImage? {
        guard let source = CGImageSourceCreateWithData(data as CFData, nil) else { return nil }
        return CGImageSourceCreateImageAtIndex(source, 0, nil)
    }
    guard let a = decode(actual), let b = decode(expected),
          a.width == b.width, a.height == b.height,
          a.alphaInfo == b.alphaInfo else { return false }
    let first = bitmap(a.width), second = bitmap(b.width)
    let rect = CGRect(x: 0, y: 0, width: a.width, height: a.height)
    first.draw(a, in: rect); second.draw(b, in: rect)
    let bytes = a.width * a.height * 4
    let p = first.data!.assumingMemoryBound(to: UInt8.self)
    let q = second.data!.assumingMemoryBound(to: UInt8.self)
    var difference = 0
    for i in 0..<bytes { difference += abs(Int(p[i]) - Int(q[i])) }
    return Double(difference) / Double(bytes) < 0.75
}

struct Catalog: Decodable {
    struct Slot: Decodable {
        let filename: String
        let size: String?
        let scale: String
    }
    let images: [Slot]
}

func generate(_ directory: URL, slots: Int, launch: Bool = false, opaque: Bool) throws {
    let data = try Data(contentsOf: directory.appendingPathComponent("Contents.json"))
    let images = try JSONDecoder().decode(Catalog.self, from: data).images
    precondition(images.count == slots, "Review changed icon slots")
    var pixels = [String: Int]()
    for slot in images {
        let points = launch ? 80 : Double(slot.size!.split(separator: "x")[0])!
        let size = Int(points * Double(slot.scale.dropLast())!)
        if let existing = pixels.updateValue(size, forKey: slot.filename) {
            precondition(existing == size)
        }
    }
    let files = try FileManager.default.contentsOfDirectory(atPath: directory.path)
    precondition(Set(files.filter { $0.hasSuffix(".png") }).subtracting(pixels.keys).isEmpty)
    for (name, size) in pixels {
        try persist(png(render(opaque ? fullBleed : dark, size, opaque: opaque)), at: directory.appendingPathComponent(name))
    }
}

// The dark tile's brightest rim reaches 145 red in premultiplied sRGB.
// Both strokes exceed 200. Keep the transition between these bands antialiased.
let mask = bitmap(dark.width)
mask.draw(dark, in: CGRect(x: 0, y: 0, width: dark.width, height: dark.height))
let bytes = mask.data!.assumingMemoryBound(to: UInt8.self)
let square = bitmap(dark.width, opaque: true)
let rgb = square.data!.assumingMemoryBound(to: UInt8.self)
let backdrop = [16, 18, 20] // launch storyboard
for offset in stride(from: 0, to: mask.bytesPerRow * mask.height, by: 4) {
    let alpha = min(255, max(0, (Int(bytes[offset]) - 150) * 5))
    for channel in 0..<3 {
        let value = Int(bytes[offset + channel])
        rgb[offset + channel] = UInt8((value * alpha + backdrop[channel] * (255 - alpha)) / 255)
    }
    for channel in 0..<4 { bytes[offset + channel] = UInt8(alpha) }
}
let fullBleed = square.makeImage()!
try generate(mac.appendingPathComponent("AppIcon.appiconset"), slots: 10, opaque: false)
try generate(root.appendingPathComponent("app/macos/Runner/Assets.xcassets/AppIcon.appiconset"), slots: 10, opaque: false)
try generate(ios.appendingPathComponent("AppIcon.appiconset"), slots: 19, opaque: true)
try generate(ios.appendingPathComponent("LaunchImage.imageset"), slots: 3, launch: true, opaque: true)
for theme in ["dark", "light"] {
    let file = "brand-\(theme).png"
    let data = png(render(try master(theme), 1024))
    try persist(data, at: mac.appendingPathComponent("BrandIcon.imageset/\(file)"))
    if theme == "dark" { try persist(data, at: mobile.appendingPathComponent("assets/\(file)")) }
}
let android = mobile.appendingPathComponent("android/app/src/main/res/drawable/brand.png")
precondition(android.resolvingSymlinksInPath().path == mobile.appendingPathComponent("assets/brand-dark.png").resolvingSymlinksInPath().path)

try persist(png(mask.makeImage()!), at: mac.appendingPathComponent("ExitXtrim.imageset/ExitXtrim.png"))
print("Xtrim: 20 macOS icons (Xtrim and Pro), 19 iOS slots, 3 launch images, 3 theme images, Android link and exit glyph OK")
