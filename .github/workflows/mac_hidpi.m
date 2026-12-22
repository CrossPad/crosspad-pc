// Temporary: a HiDPI virtual display (CoreGraphics' private classes) made the
// main one, for as long as this runs. The runner's own screen has no 2x mode.
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>

@interface CGVirtualDisplayDescriptor : NSObject
@property(retain) dispatch_queue_t queue;
@property(retain) NSString *name;
@property unsigned int maxPixelsWide, maxPixelsHigh, productID, vendorID, serialNum;
@property CGSize sizeInMillimeters;
@end
@interface CGVirtualDisplayMode : NSObject
- (instancetype)initWithWidth:(NSUInteger)w height:(NSUInteger)h refreshRate:(CGFloat)r;
@end
@interface CGVirtualDisplaySettings : NSObject
@property(retain) NSArray *modes;
@property unsigned int hiDPI;
@end
@interface CGVirtualDisplay : NSObject
- (instancetype)initWithDescriptor:(CGVirtualDisplayDescriptor *)d;
- (BOOL)applySettings:(CGVirtualDisplaySettings *)s;
@property(readonly) CGDirectDisplayID displayID;
@end

int main(void) {
    CGVirtualDisplayDescriptor *d = [CGVirtualDisplayDescriptor new];
    d.queue = dispatch_get_main_queue();
    d.name = @"probe";
    d.maxPixelsWide = 2880;
    d.maxPixelsHigh = 1800;
    d.sizeInMillimeters = CGSizeMake(300, 190);
    d.productID = 1; d.vendorID = 1; d.serialNum = 1;
    CGVirtualDisplay *v = [[CGVirtualDisplay alloc] initWithDescriptor:d];
    CGVirtualDisplaySettings *s = [CGVirtualDisplaySettings new];
    s.hiDPI = 1;
    s.modes = @[ [[CGVirtualDisplayMode alloc] initWithWidth:1440 height:900 refreshRate:60] ];
    if (!v || ![v applySettings:s]) { puts("no virtual display"); return 1; }
    sleep(2);
    CGDisplayConfigRef c;
    CGBeginDisplayConfiguration(&c);
    CGConfigureDisplayOrigin(c, v.displayID, 0, 0);
    CGConfigureDisplayOrigin(c, CGMainDisplayID(), 1440, 0);
    int err = CGCompleteDisplayConfiguration(c, kCGConfigureForSession);
    CGDisplayModeRef m = CGDisplayCopyDisplayMode(CGMainDisplayID());
    printf("virtual %u, config %d, main %u: %zux%zu pixels %zux%zu\n", v.displayID, err, CGMainDisplayID(),
           CGDisplayModeGetWidth(m), CGDisplayModeGetHeight(m), CGDisplayModeGetPixelWidth(m), CGDisplayModeGetPixelHeight(m));
    fflush(stdout);
    dispatch_main();
}
