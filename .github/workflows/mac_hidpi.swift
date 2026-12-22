// Temporary: switch the runner's display to a HiDPI mode, if it has one.
import CoreGraphics
let d = CGMainDisplayID()
let opts = [kCGDisplayShowDuplicateLowResolutionModes: kCFBooleanTrue!] as CFDictionary
let modes = CGDisplayCopyAllDisplayModes(d, opts) as! [CGDisplayMode]
for m in modes { print("mode \(m.width)x\(m.height) pixels \(m.pixelWidth)x\(m.pixelHeight)") }
let retina = modes.filter { $0.pixelWidth == 2 * $0.width && $0.width >= 800 }.max { $0.width < $1.width }
if let m = retina {
    var c: CGDisplayConfigRef?
    CGBeginDisplayConfiguration(&c)
    CGConfigureDisplayWithDisplayMode(c, d, m, nil)
    print("set \(m.width)x\(m.height) @2x:", CGCompleteDisplayConfiguration(c, .forSession) == .success)
} else {
    print("no HiDPI mode")
}
