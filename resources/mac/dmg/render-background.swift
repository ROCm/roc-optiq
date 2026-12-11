// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

import AppKit

struct Layout: Decodable {
    struct Position: Decodable {
        let x: CGFloat
        let y: CGFloat
    }

    let width: CGFloat
    let height: CGFloat
    let iconSize: CGFloat
    let app: Position
    let applications: Position
}

enum ArtworkError: Error {
    case invalidWordmark
    case renderFailed
}

func loadWordmark(from path: String) throws -> NSImage {
    // Reuse the same embedded PNG as the app, without a second copy of the mark.
    let header = try String(contentsOfFile: path, encoding: .utf8)
    let bytes = header.split { !$0.isLetter && !$0.isNumber }.compactMap { token in
        token.hasPrefix("0x") ? UInt8(token.dropFirst(2), radix: 16) : nil
    }
    guard let image = NSImage(data: Data(bytes)) else {
        throw ArtworkError.invalidWordmark
    }
    return image
}

func color(_ hex: UInt32) -> NSColor {
    NSColor(srgbRed: CGFloat((hex >> 16) & 255) / 255,
            green: CGFloat((hex >> 8) & 255) / 255,
            blue: CGFloat(hex & 255) / 255, alpha: 1)
}

func stroke(_ points: [CGPoint], ink: NSColor, width: CGFloat) {
    let path = NSBezierPath()
    path.move(to: points[0])
    for point in points.dropFirst() {
        path.line(to: point)
    }
    path.lineWidth = width
    path.lineCapStyle = .round
    path.lineJoinStyle = .round
    ink.setStroke()
    path.stroke()
}

// Finder draws the picture at its own size and fills the rest of an enlarged window with white,
// so the body is white and the header runs past any screen width.
let backdropWidth: CGFloat = 3840

func render(_ layout: Layout, wordmark: NSImage, scale: CGFloat, to output: URL) throws {
    let width = layout.width
    let height = layout.height
    guard let context = CGContext(data: nil, width: Int(backdropWidth * scale),
                                  height: Int(height * scale), bitsPerComponent: 8,
                                  bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                  bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue) else {
        throw ArtworkError.renderFailed
    }
    context.translateBy(x: 0, y: height * scale)
    context.scaleBy(x: scale, y: -scale)
    NSGraphicsContext.saveGraphicsState()
    defer { NSGraphicsContext.restoreGraphicsState() }
    NSGraphicsContext.current = NSGraphicsContext(cgContext: context, flipped: true)
    NSGraphicsContext.current?.imageInterpolation = .high

    func fill(_ x: CGFloat, _ y: CGFloat, _ w: CGFloat, _ h: CGFloat, _ ink: UInt32) {
        color(ink).setFill()
        NSBezierPath(rect: CGRect(x: x, y: y, width: w, height: h)).fill()
    }

    func caption(_ string: String, x: CGFloat, y: CGFloat, font: NSFont, ink: UInt32,
                 kern: CGFloat = 0, centered: Bool = true) {
        let text = NSAttributedString(string: string, attributes: [
            .font: font, .foregroundColor: color(ink), .kern: kern,
        ])
        text.draw(at: CGPoint(x: x - (centered ? text.size().width / 2 : text.size().width), y: y))
    }

    let headerHeight: CGFloat = 128
    fill(0, 0, backdropWidth, height, 0xffffff)
    fill(0, 0, backdropWidth, headerHeight, 0x292027)
    NSGradient(starting: color(0x141318), ending: color(0x292027))?.draw(
        in: CGRect(x: 0, y: 0, width: width, height: headerHeight), angle: 0)
    fill(0, 0, 5, headerHeight, 0xe83940)
    wordmark.draw(in: CGRect(x: 36, y: 22, width: 134, height: 134 * wordmark.size.height / wordmark.size.width),
                  from: .zero, operation: .sourceOver, fraction: 1, respectFlipped: true, hints: nil)
    caption("macOS INSTALLER", x: width - 32, y: 24,
            font: .monospacedSystemFont(ofSize: 11, weight: .semibold),
            ink: 0xe3dce2, kern: 1.4, centered: false)

    caption("Drag ROCm Optiq to Applications", x: width / 2, y: headerHeight + 23,
            font: .systemFont(ofSize: 26, weight: .semibold), ink: 0x211c23)

    var tileBottom: CGFloat = 0
    for position in [layout.app, layout.applications] {
        let rect = CGRect(x: position.x - layout.iconSize / 2 - 27, y: position.y - layout.iconSize / 2 - 12,
                          width: layout.iconSize + 54, height: layout.iconSize + 40)
        tileBottom = max(tileBottom, rect.maxY)
        let tile = NSBezierPath(roundedRect: rect, xRadius: 18, yRadius: 18)
        color(0xeeedf0).setFill()
        tile.fill()
        color(0xe1dfe4).setStroke()
        tile.stroke()
    }

    let center = (layout.app.x + layout.applications.x) / 2
    let y = layout.app.y
    let left = CGPoint(x: center - 31, y: y)
    let tip = CGPoint(x: center + 31, y: y)
    stroke([left, tip], ink: color(0xc92335), width: 4)
    stroke([CGPoint(x: tip.x - 12, y: y - 12), tip, CGPoint(x: tip.x - 12, y: y + 12)],
           ink: color(0xc92335), width: 4)

    // Finder's path and status bars cover the bottom of the window, so the hint stays by the tiles.
    caption("Then open ROCm Optiq from your Applications folder.", x: width / 2, y: tileBottom + 13,
            font: .systemFont(ofSize: 13, weight: .medium), ink: 0x5d5662)

    guard let image = context.makeImage(),
          let data = NSBitmapImageRep(cgImage: image).representation(using: .png, properties: [:]) else {
        throw ArtworkError.renderFailed
    }
    try data.write(to: output, options: .atomic)
}

let arguments = CommandLine.arguments
let layout = try JSONDecoder().decode(Layout.self, from: Data(contentsOf: URL(fileURLWithPath: arguments[1])))
let wordmark = try loadWordmark(from: arguments[2])
let background = URL(fileURLWithPath: arguments[3])
let retinaBackground = background.deletingLastPathComponent()
    .appendingPathComponent(background.deletingPathExtension().lastPathComponent + "@2x.png")
try render(layout, wordmark: wordmark, scale: 1, to: background)
try render(layout, wordmark: wordmark, scale: 2, to: retinaBackground)
