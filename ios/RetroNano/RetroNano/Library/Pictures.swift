import CoreGraphics
import CryptoKit
import Foundation
import ImageIO
import UniformTypeIdentifiers

/// A title's pictures made on the phone, in every size the list keeps (as tools/librecord.py and
/// tools/build_esp32_card.py make them on the PC, and Android's library/Pictures.kt):
/// - `cover.jpg` / `shot.jpg`: full size (the web launcher's pages), at most `full` on the long side
/// - `cover-phone.jpg` 600x800, `shot-phone.jpg` 480x300 (the phones)
/// - `cover-s.jpg` 120x160, `shot-s.jpg` 240x150, `icon-s.565` 36x48 (the 3.5" screens)
/// - `cover-l.jpg` 240x320, `shot-l.jpg` 960x600, `icon-l.565` 72x96 (the 10" screen), enlarged when smaller
/// JPEGs are baseline (the screens' decoder can't do progressive): ImageIO writes baseline unless asked otherwise.
/// Games: the cover makes the cover sizes and the icons, the screenshot the screenshot sizes. Demos and utilities:
/// one picture (kept as the screenshot) makes all of them, as the screens show it on the detail page too.
enum Pictures {
    static let full = 1280

    struct NotAPicture: Error, CustomStringConvertible { var description = "that file is not a picture" }

    /// A chosen picture, turned upright (a photo's orientation applied), at most twice `full` on the long side.
    static func load(_ data: Data) throws -> CGImage {
        guard let src = CGImageSourceCreateWithData(data as CFData, nil) else { throw NotAPicture() }
        let opts: [CFString: Any] = [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceCreateThumbnailWithTransform: true,
            kCGImageSourceThumbnailMaxPixelSize: 2 * full,
        ]
        guard let img = CGImageSourceCreateThumbnailAtIndex(src, 0, opts as CFDictionary) else { throw NotAPicture() }
        return img
    }

    /// The files for the card (name, bytes), in order, of `cover` and/or `shot` in `section`.
    static func files(section: String, cover: CGImage?, shot: CGImage?) -> [(String, Data)] {
        var out = [(String, Data)]()
        let games = section == "games"
        if let cover {
            out.append(("cover.jpg", jpeg(fit(cover, full, full), 90)))
            out.append(("cover-phone.jpg", jpeg(fit(cover, 600, 800), 75)))
            if games { detail(&out, cover) }
        }
        if let shot {
            out.append(("shot.jpg", jpeg(fit(shot, full, full), 90)))
            out.append(("shot-phone.jpg", jpeg(fit(shot, 480, 300), 75)))
            out.append(("shot-s.jpg", jpeg(fit(shot, 240, 150), 82)))
            out.append(("shot-l.jpg", jpeg(fit(shot, 960, 600, enlarge: true), 88)))
            if !games { detail(&out, shot) }
        }
        return out
    }

    /// The detail page's picture and the icons (the cover; a demo's or utility's one picture).
    private static func detail(_ out: inout [(String, Data)], _ b: CGImage) {
        out.append(("cover-s.jpg", jpeg(fit(b, 120, 160), 82)))
        out.append(("cover-l.jpg", jpeg(fit(b, 240, 320, enlarge: true), 88)))
        out.append(("icon-s.565", icon(b, 36, 48)))
        out.append(("icon-l.565", icon(b, 72, 96)))
    }

    /// The record with the new `files` (in `dir`): the full-size paths, the phones' and screens' file lists, and a new
    /// "stamp" (the file names stay when a picture is replaced: the changed stamp is what tells every copy).
    static func withFiles(_ rec: JSONValue, dir: String, files: [(String, Data)]) -> JSONValue {
        var media = rec["media"] ?? .object([])
        if media.members == nil { media = .object([]) }
        func addTo(_ list: String, _ name: String) {
            let now = (media[list]?.array ?? []).compactMap(\.string)
            if !now.contains(name) { media = media.setting(list, .array((now + [name]).map { .string($0) })) }
        }
        for (name, _) in files {
            if name == "cover.jpg" || name == "shot.jpg" {
                media = media.setting(String(name.dropLast(4)), .string("\(dir)/\(name)"))
            } else if name.hasSuffix("-phone.jpg") {
                addTo("phone_files", name)
            } else {
                addTo("screen", name)
            }
        }
        media = media.setting("stamp", .string(stamp(files)))
        return rec.setting("media", media)
    }

    /// As librecord.stamp (any change of name or bytes gives another; it need not match the PC's).
    static func stamp(_ files: [(String, Data)]) -> String {
        var h = Insecure.SHA1()
        for (name, data) in files.sorted(by: { $0.0 < $1.0 }) {
            h.update(data: Data(name.utf8))
            h.update(data: Data([0]))
            h.update(data: data)
        }
        return h.finalize().map { String(format: "%02x", $0) }.joined().prefix(10).description
    }

    /// Fit inside w x h keeping its shape; smaller ones only grow when `enlarge`. Drawn on black (a PNG's transparent
    /// parts come out black, as Pillow's convert("RGB")).
    static func fit(_ src: CGImage, _ w: Int, _ h: Int, enlarge: Bool = false) -> CGImage {
        let k = min(Double(w) / Double(src.width), Double(h) / Double(src.height))
        if k >= 1 && !enlarge && src.alphaInfo == .none { return src }
        let kk = (k >= 1 && !enlarge) ? 1 : k
        let tw = max(1, Int((Double(src.width) * kk).rounded()))
        let th = max(1, Int((Double(src.height) * kk).rounded()))
        return draw(src, canvas: (tw, th), at: (0, 0, tw, th))
    }

    /// `src` drawn into `rect` (x, y, w, h; y from the top) of a black canvas.
    private static func draw(_ src: CGImage, canvas: (Int, Int), at rect: (Int, Int, Int, Int)) -> CGImage {
        let ctx = CGContext(data: nil, width: canvas.0, height: canvas.1, bitsPerComponent: 8, bytesPerRow: canvas.0 * 4,
                            space: CGColorSpace(name: CGColorSpace.sRGB)!,
                            bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue)!
        ctx.setFillColor(CGColor(red: 0, green: 0, blue: 0, alpha: 1))
        ctx.fill(CGRect(x: 0, y: 0, width: canvas.0, height: canvas.1))
        ctx.interpolationQuality = .high
        ctx.draw(src, in: CGRect(x: rect.0, y: canvas.1 - rect.1 - rect.3, width: rect.2, height: rect.3))
        return ctx.makeImage()!
    }

    static func jpeg(_ img: CGImage, _ quality: Int) -> Data {
        let out = NSMutableData()
        let dest = CGImageDestinationCreateWithData(out, UTType.jpeg.identifier as CFString, 1, nil)!
        CGImageDestinationAddImage(dest, img, [kCGImageDestinationLossyCompressionQuality: Double(quality) / 100] as CFDictionary)
        CGImageDestinationFinalize(dest)
        return out as Data
    }

    /// An icon: the picture fitted and centred on black, raw RGB565 little-endian (icon_from_cover).
    static func icon(_ src: CGImage, _ w: Int, _ h: Int) -> Data {
        let f = fit(src, w, h)
        let tile = draw(f, canvas: (w, h), at: ((w - f.width) / 2, (h - f.height) / 2, f.width, f.height))
        return rgb565(pixels(tile))
    }

    /// ARGB pixels of an image, row by row from the top.
    static func pixels(_ img: CGImage) -> [UInt32] {
        let w = img.width, h = img.height
        var buf = [UInt8](repeating: 0, count: w * h * 4)
        let ctx = CGContext(data: &buf, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4,
                            space: CGColorSpace(name: CGColorSpace.sRGB)!,
                            bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue)!
        ctx.draw(img, in: CGRect(x: 0, y: 0, width: w, height: h))
        var out = [UInt32](repeating: 0, count: w * h)
        for i in 0..<(w * h) {
            let r = UInt32(buf[4 * i]), g = UInt32(buf[4 * i + 1]), b = UInt32(buf[4 * i + 2])
            out[i] = 0xFF00_0000 | (r << 16) | (g << 8) | b
        }
        return out
    }

    /// A title without pictures: the screens' drawn floppy icon (build_esp32_card.icon_disk, Workbench 1.x colours;
    /// the 10" one each pixel doubled), as the web launcher's Add gives it.
    static func drawnIcons() -> [(String, Data)] {
        let s = diskIcon()
        var l = [UInt32](repeating: 0, count: 72 * 96)
        for y in 0..<96 {
            for x in 0..<72 { l[y * 72 + x] = s[(y / 2) * 36 + x / 2] }
        }
        return [("icon-s.565", rgb565(s)), ("icon-l.565", rgb565(l))]
    }

    /// icon_disk(): 36x48 ARGB pixels (Pillow's rectangles include both corners).
    static func diskIcon() -> [UInt32] {
        let blue: UInt32 = 0xFF00_55AA, white: UInt32 = 0xFFFF_FFFF, black: UInt32 = 0xFF00_0000, orange: UInt32 = 0xFFFF_8800
        var px = [UInt32](repeating: blue, count: 36 * 48)
        func rect(_ x0: Int, _ y0: Int, _ x1: Int, _ y1: Int, _ fill: UInt32, _ outline: UInt32? = nil) {
            for y in y0...y1 {
                for x in x0...x1 {
                    px[y * 36 + x] = outline != nil && (x == x0 || x == x1 || y == y0 || y == y1) ? outline! : fill
                }
            }
        }
        rect(3, 5, 32, 42, white, black)
        rect(9, 5, 26, 16, black)                    // shutter
        rect(20, 7, 24, 14, white)
        rect(7, 24, 28, 40, orange, black)           // label
        return px
    }

    /// ARGB pixels as raw RGB565 little-endian (build_esp32_card.rgb565).
    static func rgb565(_ px: [UInt32]) -> Data {
        var out = Data(count: px.count * 2)
        for (i, p) in px.enumerated() {
            let r = (p >> 16) & 0xFF, g = (p >> 8) & 0xFF, b = p & 0xFF
            let v = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
            out[2 * i] = UInt8(v & 0xFF)
            out[2 * i + 1] = UInt8(v >> 8)
        }
        return out
    }
}
