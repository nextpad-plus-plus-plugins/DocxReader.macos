#import <Cocoa/Cocoa.h>
#include "SettingsWindow.h"

// Same checkboxes, order and wording as the Windows dialog
// (upstream src/docxreader.rc, IDD_SETTINGS). "Show image alternative text"
// is indented and only available while image placeholders are shown.
struct Row {
    NSString *title;
    bool docx::Options::*field;
    bool indented;
};

static const Row kRows[] = {
    {@"Show image placeholders", &docx::Options::images, false},
    {@"Show image alternative text", &docx::Options::imageAlt, true},
    {@"Convert headings to Markdown", &docx::Options::markdownHeadings, false},
    {@"Preserve tables", &docx::Options::tables, false},
    {@"Include headers and footers", &docx::Options::headers, false},
    {@"Include footnotes", &docx::Options::footnotes, false},
    {@"Include document metadata", &docx::Options::metadata, false},
    {@"Include comments", &docx::Options::comments, false},
    {@"Include hidden Word text", &docx::Options::hiddenText, false},
};
static const size_t kRowCount = sizeof(kRows) / sizeof(kRows[0]);

@interface DRSettingsController : NSObject <NSWindowDelegate> {
@public
    NSWindow *_window;
    NSMutableArray<NSButton *> *_boxes;
}
@end

@implementation DRSettingsController

- (void)imagesChanged:(NSButton *)sender {
    _boxes[1].enabled = sender.state == NSControlStateValueOn;
}

- (void)ok:(id)sender { [NSApp stopModalWithCode:NSModalResponseOK]; }
- (void)cancel:(id)sender { [NSApp stopModalWithCode:NSModalResponseCancel]; }

- (void)windowWillClose:(NSNotification *)n {
    if (NSApp.modalWindow == _window) [NSApp stopModalWithCode:NSModalResponseCancel];
}

@end

bool docx_show_settings(docx::Options& options) {
    DRSettingsController *c = [DRSettingsController new];
    c->_boxes = [NSMutableArray array];
    NSStackView *stack = [NSStackView new];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.alignment = NSLayoutAttributeLeading;
    stack.spacing = 8;
    for (size_t i = 0; i < kRowCount; ++i) {
        NSButton *box = [NSButton checkboxWithTitle:kRows[i].title target:nil action:nil];
        box.state = options.*kRows[i].field ? NSControlStateValueOn : NSControlStateValueOff;
        [c->_boxes addObject:box];
        if (kRows[i].indented) {
            NSStackView *row = [NSStackView stackViewWithViews:@[box]];
            row.edgeInsets = NSEdgeInsetsMake(0, 20, 0, 0);
            [stack addArrangedSubview:row];
        } else {
            [stack addArrangedSubview:box];
        }
    }
    c->_boxes[0].target = c;
    c->_boxes[0].action = @selector(imagesChanged:);
    c->_boxes[1].enabled = options.images;

    NSTextField *note = [NSTextField wrappingLabelWithString:@"Changes apply to documents opened or reloaded afterwards."];
    note.font = [NSFont systemFontOfSize:NSFont.smallSystemFontSize];
    note.textColor = NSColor.secondaryLabelColor;
    [stack setCustomSpacing:14 afterView:stack.arrangedSubviews.lastObject];
    [stack addArrangedSubview:note];

    NSButton *cancel = [NSButton buttonWithTitle:@"Cancel" target:c action:@selector(cancel:)];
    cancel.keyEquivalent = @"\033";
    NSButton *ok = [NSButton buttonWithTitle:@"OK" target:c action:@selector(ok:)];
    ok.keyEquivalent = @"\r";
    NSView *spacer = [NSView new];
    [spacer setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSStackView *buttons = [NSStackView stackViewWithViews:@[spacer, cancel, ok]];
    [stack setCustomSpacing:20 afterView:note];
    [stack addArrangedSubview:buttons];
    [buttons.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;
    [note.widthAnchor constraintLessThanOrEqualToConstant:300].active = YES;

    NSWindow *w = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 100, 100)
                                              styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                                                backing:NSBackingStoreBuffered defer:NO];
    w.title = @"DocxReader Settings";
    w.releasedWhenClosed = NO;
    w.delegate = c;
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    [w.contentView addSubview:stack];
    [NSLayoutConstraint activateConstraints:@[
        [stack.topAnchor constraintEqualToAnchor:w.contentView.topAnchor constant:20],
        [stack.leadingAnchor constraintEqualToAnchor:w.contentView.leadingAnchor constant:20],
        [stack.trailingAnchor constraintEqualToAnchor:w.contentView.trailingAnchor constant:-20],
        [stack.bottomAnchor constraintEqualToAnchor:w.contentView.bottomAnchor constant:-20],
    ]];
    [w.contentView layoutSubtreeIfNeeded];
    [w setContentSize:w.contentView.fittingSize];
    c->_window = w;
    [w center];
    const NSModalResponse r = [NSApp runModalForWindow:w];
    w.delegate = nil;
    [w orderOut:nil];
    if (r != NSModalResponseOK) return false;
    for (size_t i = 0; i < kRowCount; ++i)
        options.*kRows[i].field = c->_boxes[i].state == NSControlStateValueOn;
    return true;
}
