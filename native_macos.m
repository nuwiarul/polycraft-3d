// macOS AppKit OS integration for PolyCraft 3D:
//  - Finder Drag-and-Drop onto application window (transparent pass-through NSView)
//  - Dock / App Icon from embedded PNG bytes (app_icon_data.h)
//  - Native NSOpenPanel / NSSavePanel / Multi-File & Folder Picker Dialogs

#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "app_icon_data.h"

static char g_drop_path[4096];
static int32_t g_drop_len = 0;
static int g_drop_pending = 0;
static int g_hook_installed = 0;

static void pc3d_store_drop_path(NSString *path) {
    if (!path || path.length == 0) return;
    const char *u8 = [path UTF8String];
    if (!u8) return;
    size_t len = strlen(u8);
    if (len >= sizeof(g_drop_path)) len = sizeof(g_drop_path) - 1;
    memcpy(g_drop_path, u8, len);
    g_drop_path[len] = '\0';
    g_drop_len = (int32_t)len;
    g_drop_pending = 1;
}

@interface PolyCraftDropView : NSView
@end

@implementation PolyCraftDropView
- (NSView *)hitTest:(NSPoint)point {
    (void)point;
    // Pass all normal mouse clicks/drags straight through to Blood UI & 3D orbit controls!
    return nil;
}

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    NSPasteboard *pb = [sender draggingPasteboard];
    if ([pb canReadObjectForClasses:@[[NSURL class]] options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}]) {
        return NSDragOperationCopy;
    }
    return NSDragOperationNone;
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    NSPasteboard *pb = [sender draggingPasteboard];
    NSArray<NSURL *> *urls = [pb readObjectsForClasses:@[[NSURL class]]
                                               options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}];
    if (urls.count > 0 && urls[0].isFileURL) {
        pc3d_store_drop_path(urls[0].path);
        return YES;
    }
    return NO;
}
@end

static NSArray<UTType *> *pc3d_model_uttypes(void) {
    NSArray<NSString *> *exts = @[@"glb", @"gltf", @"fbx", @"obj", @"stl", @"ply", @"gz"];
    NSMutableArray<UTType *> *out = [NSMutableArray arrayWithCapacity:exts.count];
    for (NSString *ext in exts) {
        UTType *t = [UTType typeWithFilenameExtension:ext];
        if (t) [out addObject:t];
    }
    return out;
}

int32_t gv_install_drop_hook(void) {
    if (g_hook_installed) return 1;
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        if (!app) return 0;

        // Set crisp Dock icon from embedded PNG bytes
        NSData *iconData = [NSData dataWithBytesNoCopy:(void *)GV_ICON_48_PNG
                                                length:sizeof(GV_ICON_48_PNG)
                                          freeWhenDone:NO];
        NSImage *iconImg = [[NSImage alloc] initWithData:iconData];
        if (iconImg) {
            [app setApplicationIconImage:iconImg];
        }

        NSWindow *win = app.keyWindow ?: app.mainWindow;
        if (!win && app.windows.count > 0) win = app.windows[0];
        if (!win || !win.contentView) return 0;

        NSView *cv = win.contentView;
        PolyCraftDropView *dv = [[PolyCraftDropView alloc] initWithFrame:cv.bounds];
        dv.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        [dv registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
        [cv addSubview:dv positioned:NSWindowAbove relativeTo:nil];
        g_hook_installed = 1;
        return 1;
    }
}

int32_t gv_poll_dropped_file(uint8_t *out, size_t cap) {
    if (!g_hook_installed) gv_install_drop_hook();
    if (!g_drop_pending || g_drop_len <= 0) return 0;
    int32_t n = g_drop_len;
    if ((size_t)n > cap) n = (int32_t)cap;
    if (out && n > 0) memcpy(out, g_drop_path, (size_t)n);
    g_drop_pending = 0;
    g_drop_len = 0;
    return n;
}

static int32_t pc3d_copy_nsstring(NSString *s, uint8_t *out, size_t cap) {
    if (!s || !out || cap == 0) return 0;
    const char *u8 = [s UTF8String];
    if (!u8) return 0;
    size_t len = strlen(u8);
    if (len > cap) len = cap;
    memcpy(out, u8, len);
    return (int32_t)len;
}

int32_t gv_open_file_dialog(uint8_t *out, size_t cap) {
    @autoreleasepool {
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        panel.title = @"PolyCraft 3D — Open 3D Model";
        panel.canChooseFiles = YES;
        panel.canChooseDirectories = NO;
        panel.allowsMultipleSelection = NO;
        panel.allowedContentTypes = pc3d_model_uttypes();
        if ([panel runModal] == NSModalResponseOK && panel.URL) {
            return pc3d_copy_nsstring(panel.URL.path, out, cap);
        }
        return 0;
    }
}

int32_t gv_save_file_dialog(
    const uint8_t *default_name, size_t name_len,
    int32_t fmt_idx,
    uint8_t *out, size_t cap
) {
    @autoreleasepool {
        NSSavePanel *panel = [NSSavePanel savePanel];
        panel.title = @"PolyCraft 3D — Export 3D Model";
        panel.canCreateDirectories = YES;
        if (default_name && name_len > 0) {
            NSString *defStr = [[NSString alloc] initWithBytes:default_name
                                                        length:name_len
                                                      encoding:NSUTF8StringEncoding];
            if (defStr) panel.nameFieldStringValue = defStr;
        }
        NSString *ext = @"glb";
        switch (fmt_idx) {
            case 0: ext = @"glb"; break;
            case 1: ext = @"gltf"; break;
            case 2: ext = @"obj"; break;
            case 3: ext = @"stl"; break;
            case 4: ext = @"ply"; break;
            case 5: ext = @"gz"; break;
            default: break;
        }
        UTType *ut = [UTType typeWithFilenameExtension:ext];
        if (ut) panel.allowedContentTypes = @[ut];
        if ([panel runModal] == NSModalResponseOK && panel.URL) {
            return pc3d_copy_nsstring(panel.URL.path, out, cap);
        }
        return 0;
    }
}

int32_t gv_open_multi_files_dialog(uint8_t *out, size_t cap) {
    @autoreleasepool {
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        panel.title = @"PolyCraft 3D — Select Files for Batch Convert";
        panel.canChooseFiles = YES;
        panel.canChooseDirectories = NO;
        panel.allowsMultipleSelection = YES;
        panel.allowedContentTypes = pc3d_model_uttypes();
        if ([panel runModal] == NSModalResponseOK && panel.URLs.count > 0) {
            NSMutableString *joined = [NSMutableString string];
            for (NSURL *u in panel.URLs) {
                if (joined.length > 0) [joined appendString:@"\n"];
                if (u.path) [joined appendString:u.path];
            }
            return pc3d_copy_nsstring(joined, out, cap);
        }
        return 0;
    }
}

int32_t gv_pick_folder_dialog(uint8_t *out, size_t cap) {
    @autoreleasepool {
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        panel.title = @"PolyCraft 3D — Select Output Folder";
        panel.canChooseFiles = NO;
        panel.canChooseDirectories = YES;
        panel.canCreateDirectories = YES;
        panel.allowsMultipleSelection = NO;
        if ([panel runModal] == NSModalResponseOK && panel.URL) {
            return pc3d_copy_nsstring(panel.URL.path, out, cap);
        }
        return 0;
    }
}
