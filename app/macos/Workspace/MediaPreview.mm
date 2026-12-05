// SPDX-License-Identifier: GPL-3.0-or-later
#import "MediaPreview.h"
#import "DisplayUTF8.h"
#include "PreviewPosition.h"
#include "PreviewStartupWatchdog.h"
#include "PreviewVideoDecoder.h"
#import <CoreGraphics/CoreGraphics.h>
#import <QuartzCore/QuartzCore.h>
#import "QueueTable.h"
#import <AVFoundation/AVFoundation.h>
#import <AVKit/AVKit.h>
#import <CoreMedia/CoreMedia.h>
#import <AudioToolbox/AudioToolbox.h>
#import <dispatch/dispatch.h>

#include "core/queue.h"
#include "core/timecode.h"
#include "localization.h"
#include "queue_feedback.h"


#include <algorithm>
#include <cmath>
#include <chrono>
#include <limits>
#include <string>

namespace
{
NSString *text(const std::string &value)
{
    return [NSString stringWithUTF8String:value.c_str()] ?: @"";
}

CMSampleBufferRef makePreviewAudioSample(const cine::macos::PreviewAudioBlock &audio)
{
    const auto size = audio.stereo.size() * sizeof(std::int16_t);
    const auto count = audio.stereo.size() / 2;
    if (!count || audio.sampleRate <= 0)
        return nullptr;
    AudioStreamBasicDescription stream{};
    stream.mSampleRate = audio.sampleRate;
    stream.mFormatID = kAudioFormatLinearPCM;
    stream.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
    stream.mBytesPerPacket = stream.mBytesPerFrame = 4;
    stream.mFramesPerPacket = 1;
    stream.mChannelsPerFrame = 2;
    stream.mBitsPerChannel = 16;
    CMAudioFormatDescriptionRef format = nullptr;
    CMBlockBufferRef data = nullptr;
    CMSampleBufferRef sample = nullptr;
    if (CMAudioFormatDescriptionCreate(kCFAllocatorDefault, &stream, 0, nullptr, 0, nullptr,
            nullptr, &format) == noErr &&
        CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault, nullptr, size, kCFAllocatorDefault,
            nullptr, 0, size, kCMBlockBufferAssureMemoryNowFlag, &data) == noErr &&
        CMBlockBufferReplaceDataBytes(audio.stereo.data(), data, 0, size) == noErr)
    {
        if (CMAudioSampleBufferCreateReadyWithPacketDescriptions(kCFAllocatorDefault, data,
                format, count, CMTimeMakeWithSeconds(audio.seconds, audio.sampleRate), nullptr, &sample) != noErr)
            sample = nullptr;
    }
    if (format)
        CFRelease(format);
    if (data)
        CFRelease(data);
    return sample;
}

void fill(NSView *container, NSView *view)
{
    view.translatesAutoresizingMaskIntoConstraints = NO;
    [container addSubview:view];
    [NSLayoutConstraint activateConstraints:@[
        [view.leadingAnchor constraintEqualToAnchor:container.leadingAnchor],
        [view.trailingAnchor constraintEqualToAnchor:container.trailingAnchor],
        [view.topAnchor constraintEqualToAnchor:container.topAnchor],
        [view.bottomAnchor constraintEqualToAnchor:container.bottomAnchor]
    ]];
}

NSButton *iconButton(NSString *symbol, NSString *label, id target, SEL action)
{
    NSImage *image = [NSImage imageWithSystemSymbolName:symbol accessibilityDescription:nil];
    NSButton *button = image ? [NSButton buttonWithImage:image target:target action:action]
                             : [NSButton buttonWithTitle:label target:target action:action];
    button.toolTip = label;
    [button setAccessibilityLabel:label];
    return button;
}

char previewReadinessContext;
using cine::macos::finitePosition;
}

// The inspector sizes the video surface. A new poster or decoded frame
// must not contribute its pixel dimensions to the surrounding layout.
@interface CinePreviewImageView : NSImageView
@end

@implementation CinePreviewImageView
- (NSSize)intrinsicContentSize
{
    return NSMakeSize(NSViewNoIntrinsicMetric, NSViewNoIntrinsicMetric);
}
@end

// Transport is owned by the preview controls, so AVKit's internal gestures and
// shortcuts cannot restart playback while the queue is running.
@interface CinePreviewDisplay : AVPlayerView
@end

@implementation CinePreviewDisplay
- (NSSize)intrinsicContentSize
{
    return NSMakeSize(NSViewNoIntrinsicMetric, NSViewNoIntrinsicMetric);
}

- (NSView *)hitTest:(NSPoint)point
{
    return nil;
}

- (BOOL)acceptsFirstResponder
{
    return NO;
}
@end

@interface CinePreviewLoadingBadge : NSView
@end

@implementation CinePreviewLoadingBadge
- (NSView *)hitTest:(NSPoint)point
{
    return nil;
}
@end

@interface CinePreviewTimeline : NSSlider
@end

@implementation CinePreviewTimeline
- (void)keyDown:(NSEvent *)event
{
    constexpr auto modifiers = NSEventModifierFlagCommand | NSEventModifierFlagOption |
        NSEventModifierFlagControl | NSEventModifierFlagShift;
    if (self.enabled && !(event.modifierFlags & modifiers) && event.charactersIgnoringModifiers.length)
    {
        const auto key = [event.charactersIgnoringModifiers characterAtIndex:0];
        const bool backward = key == NSLeftArrowFunctionKey || key == NSDownArrowFunctionKey;
        const bool forward = key == NSRightArrowFunctionKey || key == NSUpArrowFunctionKey;
        if (backward || forward || key == NSHomeFunctionKey || key == NSEndFunctionKey)
        {
            // GTK's scale uses a fixed step, independent of media duration.
            const double value = key == NSHomeFunctionKey ? self.minValue :
                key == NSEndFunctionKey ? self.maxValue :
                std::clamp(self.doubleValue + (backward ? -0.04 : 0.04), self.minValue, self.maxValue);
            if (value != self.doubleValue)
            {
                self.doubleValue = value;
                [self sendAction:self.action to:self.target];
            }
            return;
        }
    }
    [super keyDown:event];
}
@end

@implementation MediaPreview
{
    NSView *content;
    NSLayoutConstraint *retryHeight;
    NSLayoutConstraint *retryGap;
    CinePreviewDisplay *display;
    NSImageView *posterView;
    NSImage *sourcePoster;
    NSImage *nativeStillImage;
    NSImage *firstFrameImage;
    cine::macos::PreviewFrameSize firstFrameBounds;
    NSTextField *message;
    CinePreviewLoadingBadge *loadingBadge;
    NSProgressIndicator *loadingIndicator;
    NSTextField *loadingLabel;
    NSLayoutConstraint *messageCenter;
    NSLayoutConstraint *messageBottom;
    NSTextField *positionLabel;
    NSSlider *timeline;
    NSButton *playButton;
    NSButton *stopButton;
    NSButton *previousButton;
    NSButton *nextButton;
    NSButton *muteButton;
    NSButton *retryButton;
    NSButton *failureLogButton;
    NSTextField *failureCaption;
    NSStackView *retryRow;
    AVPlayer *player;
    id endObserver;
    id failureObserver;
    NSTimer *timer;
    NSTimeInterval pollingInterval;
    NSString *errorDetail;
    NSString *nativePreviewIssue;
    std::string sourcePath;
    std::size_t seekGeneration;
    cine::macos::PreviewStartupWatchdog startupWatchdog;
    unsigned sourceID;
    double duration;
    double position;
    double lastReportedPosition;
    double frameStep;
    BOOL sourceLoading;
    BOOL sourceReady;
    BOOL sourceHasVideo;
    BOOL sourceHasAudio;
    BOOL active;
    BOOL playbackAllowed;
    BOOL invalidated;
    BOOL requestedPlay;
    BOOL seeking;
    BOOL initialSeek;
    BOOL firstVideoFrameReady;
    BOOL nativeVideoPrimed;
    BOOL sourceIsHEVC;
    double nativeStillPosition;
    std::shared_ptr<std::atomic_bool> nativeStillRequest;
    BOOL ended;
    NSImageView *fallbackPicture;
    dispatch_queue_t fallbackQueue;
    std::shared_ptr<std::atomic_bool> fallbackCancel;
    std::shared_ptr<cine::macos::PreviewVideoDecoder> fallbackDecoder;
    std::shared_ptr<cine::macos::PreviewVideoFrame> nextFallbackFrame;
    std::shared_ptr<std::atomic_bool> fallbackRequest;
    BOOL fallbackPending;
    BOOL fallbackEOF;
    dispatch_queue_t fallbackAudioQueue;
    std::shared_ptr<std::atomic_bool> fallbackAudioRequest;
    std::shared_ptr<cine::macos::PreviewAudioDecoder> fallbackAudio;
    AVSampleBufferAudioRenderer *fallbackRenderer;
    AVSampleBufferRenderSynchronizer *fallbackClock;
    BOOL fallbackAudioPending;
    BOOL fallbackAudioEOF;
    BOOL fallbackAudioQueued;
    BOOL fallbackAudioReady;
    double fallbackAudioEnd;
    std::chrono::steady_clock::time_point fallbackTick;

}

- (instancetype)init
{
    self = [super init];
    if (!self)
        return nil;

    playbackAllowed = YES;
    lastReportedPosition = std::numeric_limits<double>::quiet_NaN();
    NSView *surface = [[NSView alloc] init];
    NSLayoutConstraint *minimumSurfaceHeight = [surface.heightAnchor constraintGreaterThanOrEqualToConstant:65];
    minimumSurfaceHeight.priority = NSLayoutPriorityDefaultHigh;
    minimumSurfaceHeight.active = YES;
    display = [[CinePreviewDisplay alloc] initWithFrame:NSZeroRect];
    display.controlsStyle = AVPlayerViewControlsStyleNone;
    [self createPlayer];
    [display setAccessibilityLabel:@"Media preview"];
    fill(surface, display);

    posterView = [[CinePreviewImageView alloc] init];
    posterView.imageScaling = NSImageScaleProportionallyUpOrDown;
    [posterView setAccessibilityLabel:@"Source thumbnail"];
    fill(surface, posterView);

    fallbackPicture = [[CinePreviewImageView alloc] init];
    fallbackPicture.identifier = @"DecodedPreviewFrame";
    fallbackPicture.imageScaling = NSImageScaleProportionallyUpOrDown;
    fallbackPicture.hidden = YES;
    fill(surface, fallbackPicture);
    fallbackQueue = dispatch_queue_create("org.cineencoder.preview-video", DISPATCH_QUEUE_SERIAL);
    fallbackAudioQueue = dispatch_queue_create("org.cineencoder.preview-audio", DISPATCH_QUEUE_SERIAL);

    message = [NSTextField labelWithString:@""];
    message.hidden = YES;
    message.translatesAutoresizingMaskIntoConstraints = NO;
    message.alignment = NSTextAlignmentCenter;
    message.lineBreakMode = NSLineBreakByTruncatingTail;
    message.font = [NSFont systemFontOfSize:11 weight:NSFontWeightRegular];
    // Match GTK's subdued caption on the empty video surface.
    message.textColor = [NSColor colorWithWhite:0.8 alpha:1];
    message.backgroundColor = [NSColor colorWithWhite:0.09 alpha:0.86];
    message.drawsBackground = NO;
    [surface addSubview:message];
    messageCenter = [message.centerYAnchor constraintEqualToAnchor:surface.centerYAnchor];
    messageBottom = [message.bottomAnchor constraintEqualToAnchor:surface.bottomAnchor];
    [NSLayoutConstraint activateConstraints:@[
        [message.leadingAnchor constraintEqualToAnchor:surface.leadingAnchor constant:12],
        [message.trailingAnchor constraintEqualToAnchor:surface.trailingAnchor constant:-12],
        messageCenter
    ]];

    loadingBadge = [[CinePreviewLoadingBadge alloc] init];
    loadingBadge.translatesAutoresizingMaskIntoConstraints = NO;
    loadingBadge.wantsLayer = YES;
    loadingBadge.layer.backgroundColor = [NSColor colorWithWhite:0.09 alpha:0.82].CGColor;
    loadingBadge.layer.cornerRadius = 9;
    loadingBadge.hidden = YES;
    [surface addSubview:loadingBadge];

    loadingIndicator = [[NSProgressIndicator alloc] init];
    loadingIndicator.style = NSProgressIndicatorStyleSpinning;
    loadingIndicator.controlSize = NSControlSizeSmall;
    loadingIndicator.indeterminate = YES;
    loadingIndicator.translatesAutoresizingMaskIntoConstraints = NO;
    [loadingBadge addSubview:loadingIndicator];

    loadingLabel = [NSTextField labelWithString:text(cine::ui::tr("Opening preview…"))];
    loadingLabel.font = message.font;
    loadingLabel.textColor = NSColor.whiteColor;
    loadingLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    loadingLabel.translatesAutoresizingMaskIntoConstraints = NO;
    [loadingBadge addSubview:loadingLabel];
    [NSLayoutConstraint activateConstraints:@[
        [loadingBadge.centerXAnchor constraintEqualToAnchor:surface.centerXAnchor],
        [loadingBadge.centerYAnchor constraintEqualToAnchor:surface.centerYAnchor],
        [loadingBadge.widthAnchor constraintLessThanOrEqualToAnchor:surface.widthAnchor],
        [loadingBadge.heightAnchor constraintEqualToConstant:30],
        [loadingIndicator.leadingAnchor constraintEqualToAnchor:loadingBadge.leadingAnchor constant:10],
        [loadingIndicator.centerYAnchor constraintEqualToAnchor:loadingBadge.centerYAnchor],
        [loadingIndicator.widthAnchor constraintEqualToConstant:16],
        [loadingIndicator.heightAnchor constraintEqualToAnchor:loadingIndicator.widthAnchor],
        [loadingLabel.leadingAnchor constraintEqualToAnchor:loadingIndicator.trailingAnchor constant:6],
        [loadingLabel.trailingAnchor constraintEqualToAnchor:loadingBadge.trailingAnchor constant:-10],
        [loadingLabel.centerYAnchor constraintEqualToAnchor:loadingBadge.centerYAnchor]
    ]];

    timeline = [[CinePreviewTimeline alloc] initWithFrame:NSZeroRect];
    timeline.minValue = 0;
    timeline.maxValue = 1;
    timeline.doubleValue = 0;
    timeline.target = self;
    timeline.action = @selector(seekSlider:);
    // Match GTK's live scrub. Superseded seek completions are ignored.
    timeline.continuous = YES;
    [timeline setAccessibilityLabel:text(cine::ui::tr("Preview timeline"))];
    positionLabel = [NSTextField labelWithString:@""];
    positionLabel.font = [NSFont monospacedDigitSystemFontOfSize:11 weight:NSFontWeightRegular];
    positionLabel.alignment = NSTextAlignmentRight;
    positionLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    [positionLabel setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    [positionLabel setAccessibilityLabel:text(cine::ui::tr("Preview timecode"))];

    playButton = iconButton(@"play.fill", text(cine::ui::tr("Play")), self, @selector(togglePlay:));
    stopButton = iconButton(@"stop.fill", text(cine::ui::tr("Stop")), self, @selector(stop:));
    previousButton = iconButton(@"backward.end.fill", text(cine::ui::tr("Previous Frame")), self, @selector(previousFrame:));
    nextButton = iconButton(@"forward.end.fill", text(cine::ui::tr("Next Frame")), self, @selector(nextFrame:));
    muteButton = [NSButton buttonWithTitle:text(cine::ui::tr("Mute")) target:self action:@selector(toggleMute:)];
    retryButton = [NSButton buttonWithTitle:text(cine::ui::tr("Retry preview")) target:self action:@selector(retry:)];
    failureLogButton = [NSButton buttonWithTitle:text(cine::ui::tr("View log")) target:self action:@selector(openFailureLog:)];
    [failureLogButton setAccessibilityLabel:text(cine::ui::tr("View preview error in Log"))];
    failureCaption = [NSTextField labelWithString:text(cine::ui::tr("Preview unavailable"))];
    failureCaption.textColor = NSColor.systemRedColor;
    failureCaption.lineBreakMode = NSLineBreakByTruncatingTail;
    [failureCaption setContentHuggingPriority:NSLayoutPriorityDefaultLow - 1
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    [failureCaption setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
        forOrientation:NSLayoutConstraintOrientationHorizontal];
    retryRow = [NSStackView stackViewWithViews:@[failureCaption, retryButton, failureLogButton]];
    retryRow.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    retryRow.distribution = NSStackViewDistributionFill;
    retryRow.alignment = NSLayoutAttributeCenterY;
    retryRow.spacing = 6;
    retryRow.hidden = YES;
    NSView *transportSpacer = [[NSView alloc] init];
    NSStackView *transport = [NSStackView stackViewWithViews:@[playButton, stopButton, previousButton, nextButton,
        muteButton, transportSpacer, positionLabel]];
    transport.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    transport.distribution = NSStackViewDistributionFill;
    transport.alignment = NSLayoutAttributeCenterY;
    transport.spacing = 4;
    content = [[NSView alloc] init];
    for (NSView *part in @[surface, timeline, transport, retryRow])
    {
        part.translatesAutoresizingMaskIntoConstraints = NO;
        [content addSubview:part];
    }
    retryHeight = [retryRow.heightAnchor constraintEqualToConstant:0];
    retryGap = [retryRow.topAnchor constraintEqualToAnchor:transport.bottomAnchor];
    [NSLayoutConstraint activateConstraints:@[
        [surface.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:6],
        [surface.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-6],
        [surface.topAnchor constraintEqualToAnchor:content.topAnchor constant:4],
        [retryRow.leadingAnchor constraintEqualToAnchor:surface.leadingAnchor],
        [retryRow.widthAnchor constraintEqualToAnchor:surface.widthAnchor],
        retryHeight, retryGap,
        [timeline.leadingAnchor constraintEqualToAnchor:surface.leadingAnchor],
        [timeline.widthAnchor constraintEqualToAnchor:surface.widthAnchor],
        [timeline.topAnchor constraintEqualToAnchor:surface.bottomAnchor constant:4],
        [timeline.heightAnchor constraintEqualToConstant:timeline.intrinsicContentSize.height],
        [transport.leadingAnchor constraintEqualToAnchor:surface.leadingAnchor],
        [transport.widthAnchor constraintEqualToAnchor:surface.widthAnchor],
        [transport.topAnchor constraintEqualToAnchor:timeline.bottomAnchor constant:4],
        [transport.heightAnchor constraintEqualToConstant:muteButton.intrinsicContentSize.height],
        [retryRow.bottomAnchor constraintEqualToAnchor:content.bottomAnchor constant:-4]
    ]];
    [self refreshDisplay];
    return self;
}

- (void)setRetryVisible:(BOOL)visible
{
    const CGFloat height = visible ? std::max(retryButton.intrinsicContentSize.height,
        failureLogButton.intrinsicContentSize.height) : 0;
    const CGFloat gap = visible ? 4 : 0;
    if (retryHeight.constant != height)
        retryHeight.constant = height;
    if (retryGap.constant != gap)
        retryGap.constant = gap;
    if (retryRow.hidden == visible)
        retryRow.hidden = !visible;
}

- (NSView *)view
{
    return content;
}

- (BOOL)isPlaybackEnabled
{
    return playbackAllowed;
}

- (void)setPlaybackEnabled:(BOOL)enabled
{
    if (playbackAllowed == enabled)
        return;
    playbackAllowed = enabled;
    if (!enabled)
    {
        [self pause];
        NSResponder *focus = content.window.firstResponder;
        if (active && self.returnFocusToQueue &&
            (focus == playButton || focus == stopButton || focus == previousButton ||
                focus == nextButton || focus == muteButton || focus == timeline || focus == retryButton))
            self.returnFocusToQueue();
    }
    [self openSourceIfNeeded];
    [self refreshDisplay];
}

- (void)updateEntry:(const cine::QueueEntry *)entry
{
    if (invalidated)
        return;
    const unsigned newID = entry ? entry->id : 0;
    const BOOL newReady = entry && entry->ready && std::isfinite(entry->info.duration) && entry->info.duration > 0;
    const BOOL newLoading = entry && entry->loading && !entry->ready;
    const std::string newPath = entry ? entry->path : std::string{};
    const double newDuration = newReady ? entry->info.duration : 0.0;
    const BOOL hasAudio = entry && std::any_of(entry->info.tracks.begin(), entry->info.tracks.end(),
        [](const auto &track) { return track.type == cine::Job::MediaType::Audio; });
    BOOL hasVideo = NO;
    const auto *primaryVideo = entry ? cine::primaryVideoTrack(entry->info) : nullptr;
    const BOOL isHEVC = primaryVideo && primaryVideo->codec == "hevc";
    double newFrameStep = 0.04;
    if (entry)
        for (const auto &track : entry->info.tracks)
        {
            if (track.type != cine::Job::MediaType::Video || cine::macos::previewIsAttachedPicture(track.disposition))
                continue;
            hasVideo = YES;
            // GTK uses the first video stream with a known frame rate,
            // even if a later stream is marked as the default.
            if (std::isfinite(track.fps) && track.fps > 0 && std::isfinite(1.0 / track.fps))
            {
                newFrameStep = 1.0 / track.fps;
                break;
            }
        }
    if (sourceID == newID && sourceReady == newReady && sourceLoading == newLoading && sourcePath == newPath &&
        duration == newDuration && sourceHasVideo == hasVideo && sourceHasAudio == hasAudio &&
        sourceIsHEVC == isHEVC && frameStep == newFrameStep)
        return;

    [self closeCurrentItem];
    sourceID = newID;
    sourceReady = newReady;
    sourceLoading = newLoading;
    sourcePath = newPath;
    sourceHasVideo = hasVideo;
    sourceIsHEVC = isHEVC;
    sourceHasAudio = hasAudio;
    duration = newDuration;
    position = newReady ? finitePosition(entry->cursor, duration) : 0.0;
    lastReportedPosition = position;
    frameStep = newFrameStep;
    timeline.maxValue = std::max(0.001, duration);
    sourcePoster = entry && !entry->poster.pixels.empty() ? CineQueuePoster(entry->poster) : nil;
    [self openSourceIfNeeded];
    [self refreshDisplay];
}

- (void)seekWhenVisibleForSource:(unsigned)identifier seconds:(double)seconds
{
    if (invalidated || !sourceReady || identifier != sourceID || !std::isfinite(seconds))
        return;
    if (active && playbackAllowed && [self hasReadyItem])
        [self seekToSeconds:seconds];
    else
    {
        // Let an opening fallback publish its decoder. Once ready, the
        // deferred seek below supersedes its initial frame and audio.
        if (!fallbackCancel || [self hasReadyItem])
            ++seekGeneration;
        seeking = NO;
        ended = NO;
        position = finitePosition(seconds, duration);
        initialSeek = YES;
        [self refreshDisplay];
    }
}

- (void)setActive:(BOOL)selected
{
    if (invalidated || selected == active)
        return;
    if (!selected)
        [self pause];
    active = selected;
    if (active)
        [self openSourceIfNeeded];
    else
    {
        [timer invalidate];
        timer = nil;
    }
    [self refreshDisplay];
}

- (void)updatePolling
{
    if (!active)
        return;
    const BOOL playing = requestedPlay && playbackAllowed;
    const NSTimeInterval playbackInterval = fallbackCancel && sourceHasVideo ?
        std::clamp(frameStep, 1.0 / 60, 1.0 / 30) : 1.0 / 30;
    const NSTimeInterval interval = playing ? playbackInterval : 0.15;
    if (timer && pollingInterval == interval)
        return;
    [timer invalidate];
    pollingInterval = interval;
    __weak MediaPreview *weakSelf = self;
    timer = [NSTimer timerWithTimeInterval:interval repeats:YES block:^(NSTimer *tick) {
        [weakSelf refreshDisplay];
    }];
    // Keep native slider tracking independent from periodic UI refresh.
    [NSRunLoop.mainRunLoop addTimer:timer forMode:NSDefaultRunLoopMode];
}

- (void)createPlayer
{
    const BOOL muted = player.muted;
    player = [[AVPlayer alloc] init];
    player.muted = muted;
    player.actionAtItemEnd = AVPlayerActionAtItemEndPause;
    display.player = player;
}

- (void)openSourceIfNeeded
{
    if (invalidated || !active || !playbackAllowed || !sourceReady || player.currentItem || fallbackCancel || errorDetail)
        return;
    NSURL *url = [NSURL fileURLWithFileSystemRepresentation:sourcePath.c_str()
        isDirectory:NO relativeToURL:nil];
    if (!url)
    {
        [self failWithDetail:@"Could not open the source file."];
        return;
    }
    AVPlayerItem *item = [AVPlayerItem playerItemWithURL:url];
    if (!item)
    {
        [self failWithDetail:@"Could not create a player for the source."];
        return;
    }
    // An AVPlayer itself can be terminally failed. A different source must
    // not inherit a failed player from an unsupported selection.
    if (player.status == AVPlayerStatusFailed)
        [self createPlayer];
    [player replaceCurrentItemWithPlayerItem:item];
    // A ready item at time zero does not necessarily present a paused
    // frame. Seek explicitly so opening a source also primes the display.
    initialSeek = initialSeek || sourceIsHEVC || position > 0;
    __weak MediaPreview *weakSelf = self;
    endObserver = [NSNotificationCenter.defaultCenter addObserverForName:AVPlayerItemDidPlayToEndTimeNotification
        object:item queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *notification) {
            MediaPreview *owner = weakSelf;
            if (owner && !owner->invalidated && owner->player.currentItem == notification.object &&
                !owner->seeking && !owner->initialSeek)
            {
                // A queued end notification can arrive after a rewind on
                // the same item. Use AVFoundation's duration for this check.
                const double end = CMTimeGetSeconds(owner->player.currentItem.duration);
                const double current = CMTimeGetSeconds(owner->player.currentTime);
                const double tolerance = std::clamp(owner->frameStep * 2, 0.05, 0.25);
                if (std::isfinite(end) && std::isfinite(current) && current < end - tolerance)
                    return;
                owner->ended = YES;
                owner->requestedPlay = NO;
                owner->position = owner->duration;
                [owner refreshDisplay];
            }
        }];
    failureObserver = [NSNotificationCenter.defaultCenter
        addObserverForName:AVPlayerItemFailedToPlayToEndTimeNotification object:item
        queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *notification) {
            MediaPreview *owner = weakSelf;
            if (owner && !owner->invalidated && owner->player.currentItem == notification.object)
                [owner fail:notification.userInfo[AVPlayerItemFailedToPlayToEndTimeErrorKey]];
        }];
    [item addObserver:self forKeyPath:@"status" options:0 context:&previewReadinessContext];
    [display addObserver:self forKeyPath:@"readyForDisplay" options:0 context:&previewReadinessContext];
}

- (void)observeValueForKeyPath:(NSString *)keyPath ofObject:(id)object
    change:(NSDictionary *)change context:(void *)context
{
    if (context != &previewReadinessContext)
    {
        [super observeValueForKeyPath:keyPath ofObject:object change:change context:context];
        return;
    }
    __weak MediaPreview *weakSelf = self;
    dispatch_async(dispatch_get_main_queue(), ^{
        MediaPreview *owner = weakSelf;
        if (owner && owner->player.currentItem && (owner->player.currentItem == object || owner->display == object))
            [owner refreshDisplay];
    });
}

- (void)removeObservers
{
    if (endObserver)
    {
        [display removeObserver:self forKeyPath:@"readyForDisplay" context:&previewReadinessContext];
        [player.currentItem removeObserver:self forKeyPath:@"status" context:&previewReadinessContext];
        [NSNotificationCenter.defaultCenter removeObserver:endObserver];
    }
    if (failureObserver)
        [NSNotificationCenter.defaultCenter removeObserver:failureObserver];
    endObserver = nil;
    failureObserver = nil;
}

- (void)setLoadingVisible:(BOOL)visible
{
    if (loadingBadge.hidden == !visible)
        return;
    loadingBadge.hidden = !visible;
    if (visible)
        [loadingIndicator startAnimation:nil];
    else
        [loadingIndicator stopAnimation:nil];
}

- (void)discardNativeStill
{
    if (nativeStillRequest)
        nativeStillRequest->store(true);
    nativeStillRequest.reset();
    nativeStillImage = nil;
}

- (void)closeCurrentItem
{
    ++seekGeneration;
    if (fallbackCancel)
        fallbackCancel->store(true);
    [self resetFallbackAudio];
    fallbackAudio.reset();
    fallbackAudioReady = NO;
    fallbackCancel.reset();
    if (fallbackRequest)
        fallbackRequest->store(true);
    fallbackRequest.reset();
    fallbackDecoder.reset();
    nextFallbackFrame.reset();
    fallbackPending = fallbackEOF = NO;
    fallbackTick = {};
    fallbackPicture.image = nil;
    fallbackPicture.hidden = YES;
    [self removeObservers];
    [player pause];
    [player.currentItem cancelPendingSeeks];
    [player replaceCurrentItemWithPlayerItem:nil];
    requestedPlay = NO;
    ended = NO;
    seeking = NO;
    initialSeek = NO;
    firstVideoFrameReady = NO;
    nativeVideoPrimed = NO;
    [self discardNativeStill];
    firstFrameImage = nil;
    startupWatchdog = {};
    errorDetail = nil;
    nativePreviewIssue = nil;
}

- (void)fail:(NSError *)error
{
    [self handleNativeFailure:error.localizedDescription];
}

- (void)handleNativeFailure:(NSString *)detail
{
    if ((sourceHasVideo || sourceHasAudio) && !fallbackCancel)
        [self startFallbackWithNativeIssue:detail.length ? detail : @"Could not open the source."];
    else
        [self failWithDetail:detail];
}

- (void)startFallbackWithNativeIssue:(NSString *)detail
{
    const BOOL resume = requestedPlay;
    [self closeCurrentItem];
    requestedPlay = resume;
    nativePreviewIssue = [detail copy];
    fallbackCancel = std::make_shared<std::atomic_bool>(false);
    [self resetFallbackAudio];
    if (sourceHasAudio)
        [self requestFallbackAudioAt:position seek:YES];
    else
        fallbackAudioEOF = YES;
    if (sourceHasVideo)
        [self requestFallbackFrameAt:cine::macos::previewSeek(position, duration).decoderPosition seek:YES];
    else
        fallbackEOF = YES;
    [self refreshDisplay];
}

- (cine::macos::PreviewFrameSize)previewPixelBounds
{
    if (!display.window || NSIsEmptyRect(display.bounds))
        return {};
    const NSSize pixels = [display convertRectToBacking:display.bounds].size;
    const bool portrait = pixels.height > pixels.width;
    return {int(std::clamp(std::ceil(pixels.width), 1.0, portrait ? 1080.0 : 1920.0)),
        int(std::clamp(std::ceil(pixels.height), 1.0, portrait ? 1920.0 : 1080.0))};
}

- (NSImage *)imageForPreviewFrame:(std::shared_ptr<cine::macos::PreviewVideoFrame>)frame
{
    // Core Graphics can retain the pixels past the next display tick.
    // Keep the decoder's buffer alive until the image releases its provider.
    NSData *bytes = [[NSData alloc] initWithBytesNoCopy:frame->bgra.data() length:frame->bgra.size()
        deallocator:^(void *, NSUInteger) { (void)frame; }];
    CGDataProviderRef provider = bytes ? CGDataProviderCreateWithCFData((__bridge CFDataRef)bytes) : nullptr;
    CGColorSpaceRef colors = CGColorSpaceCreateDeviceRGB();
    CGImageRef image = provider && colors ? CGImageCreate(frame->width, frame->height, 8, 32,
        frame->width * 4, colors, kCGBitmapByteOrder32Little | kCGImageAlphaNoneSkipFirst,
        provider, nullptr, true, kCGRenderingIntentDefault) : nullptr;
    NSImage *result = image ? [[NSImage alloc] initWithCGImage:image size:NSZeroSize] : nil;
    if (image)
        CGImageRelease(image);
    if (colors)
        CGColorSpaceRelease(colors);
    if (provider)
        CGDataProviderRelease(provider);
    return result;
}

- (BOOL)showFallbackFrame:(std::shared_ptr<cine::macos::PreviewVideoFrame>)frame
{
    NSImage *image = [self imageForPreviewFrame:frame];
    if (!image)
    {
        [self failWithDetail:@"Could not display the decoded preview frame."];
        return NO;
    }
    fallbackPicture.image = image;
    fallbackPicture.hidden = NO;
    return YES;
}

- (void)requestNativeStillAt:(double)seconds
{
    [self discardNativeStill];
    nativeStillRequest = std::make_shared<std::atomic_bool>(false);
    const auto request = nativeStillRequest;
    nativeStillPosition = seconds;
    const auto bounds = [self previewPixelBounds];
    if (seconds == 0 && firstFrameImage)
    {
        nativeStillImage = firstFrameImage;
        if (bounds.width <= firstFrameBounds.width && bounds.height <= firstFrameBounds.height)
            return;
    }
    const auto path = sourcePath;
    __weak MediaPreview *weakSelf = self;
    dispatch_async(fallbackQueue, ^{
        if (request->load())
            return;
        auto frame = std::make_shared<cine::macos::PreviewVideoFrame>();
        try
        {
            cine::macos::PreviewVideoDecoder decoder(path, request);
            if (seconds > 0)
                decoder.seek(seconds);
            if (!decoder.read(*frame, nullptr, bounds))
                frame.reset();
        }
        catch (const std::exception &)
        {
            // This still is supplemental. Native playback can still work.
            frame.reset();
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            MediaPreview *owner = weakSelf;
            if (!owner || request->load())
                return;
            NSImage *image = frame ? [owner imageForPreviewFrame:frame] : nil;
            if (image)
            {
                owner->nativeStillImage = image;
                if (seconds == 0)
                {
                    owner->firstFrameImage = image;
                    owner->firstFrameBounds = bounds;
                }
            }
            [owner refreshDisplay];
        });
    });
}

- (void)requestFallbackFrameAt:(double)seconds seek:(BOOL)shouldSeek
{
    // Main queue owns playback state. Only the serial worker touches the decoder.
    fallbackPending = YES;
    if (fallbackRequest)
        fallbackRequest->store(true);
    fallbackRequest = std::make_shared<std::atomic_bool>(false);
    const auto superseded = fallbackRequest;
    const auto cancellation = fallbackCancel;
    const auto generation = seekGeneration;
    const auto decoder = fallbackDecoder;
    const auto path = sourcePath;
    const auto bounds = [self previewPixelBounds];
    __weak MediaPreview *weakSelf = self;
    dispatch_async(fallbackQueue, ^{
        if (cancellation->load() || superseded->load())
            return;
        auto reader = decoder;
        auto frame = std::make_shared<cine::macos::PreviewVideoFrame>();
        NSString *failure = nil;
        try
        {
            if (!reader)
                reader = std::make_shared<cine::macos::PreviewVideoDecoder>(path, cancellation);
            if (shouldSeek && (decoder || seconds > 0))
                reader->seek(seconds);
            if (!reader->read(*frame, superseded.get(), bounds, shouldSeek ? 0 : seconds))
                frame.reset();
        }
        catch (const std::exception &error)
        {
            failure = CineDisplayUTF8(error.what());
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            MediaPreview *owner = weakSelf;
            if (!owner || cancellation->load() || superseded->load() || owner->seekGeneration != generation)
                return;
            owner->fallbackPending = owner->seeking = NO;
            if (failure || (!frame && !owner->fallbackPicture.image))
            {
                [owner failWithDetail:failure ?: @"No video frames could be decoded."];
                return;
            }
            owner->fallbackDecoder = reader;
            owner->fallbackEOF = !frame;
            if (frame && shouldSeek)
            {
                if (![owner showFallbackFrame:frame])
                    return;
                if (seconds == 0)
                    owner->firstFrameImage = owner->fallbackPicture.image;
            }
            else
                owner->nextFallbackFrame = frame;
            [owner refreshDisplay];
        });
    });
}

- (void)resetFallbackAudio
{
    if (fallbackAudioRequest)
        fallbackAudioRequest->store(true);
    fallbackAudioRequest.reset();
    fallbackClock.rate = 0;
    [fallbackRenderer flush];
    fallbackClock = nil;
    fallbackRenderer = nil;
    fallbackAudioPending = fallbackAudioEOF = fallbackAudioQueued = NO;
    fallbackAudioEnd = position;
}

- (void)requestFallbackAudioAt:(double)seconds seek:(BOOL)shouldSeek
{
    fallbackAudioPending = YES;
    fallbackAudioRequest = std::make_shared<std::atomic_bool>(false);
    const auto request = fallbackAudioRequest;
    const auto cancellation = fallbackCancel;
    const auto decoder = fallbackAudio;
    const auto path = sourcePath;
    __weak MediaPreview *weakSelf = self;
    dispatch_async(fallbackAudioQueue, ^{
        if (cancellation->load() || request->load())
            return;
        auto reader = decoder;
        auto blocks = std::make_shared<std::vector<cine::macos::PreviewAudioBlock>>();
        bool eof = false;
        NSString *audioFailure = nil;
        try
        {
            if (!reader)
                reader = std::make_shared<cine::macos::PreviewAudioDecoder>(path, cancellation);
            if (shouldSeek && (decoder || seconds > 0))
                reader->seek(seconds);
            double length = 0;
            while (length < 0.25 && blocks->size() < 32 && !request->load() && !cancellation->load())
            {
                cine::macos::PreviewAudioBlock block;
                if (!reader->read(block, request.get()))
                {
                    eof = true;
                    break;
                }
                length += block.stereo.size() / (2.0 * block.sampleRate);
                blocks->push_back(std::move(block));
            }
        }
        catch (const std::exception &error)
        {
            audioFailure = CineDisplayUTF8(error.what());
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            MediaPreview *owner = weakSelf;
            if (!owner || cancellation->load() || request->load())
                return;
            owner->fallbackAudioPending = NO;
            owner->fallbackAudioEOF = eof || audioFailure != nil;
            owner->fallbackAudio = reader;
            if (audioFailure)
            {
                [owner resetFallbackAudio];
                owner->fallbackAudioEOF = YES;
            }
            for (const auto &block : *blocks)
            {
                if (audioFailure)
                    break;
                CMSampleBufferRef sample = makePreviewAudioSample(block);
                if (!sample)
                    continue;
                if (!owner->fallbackRenderer)
                {
                    owner->fallbackRenderer = [[AVSampleBufferAudioRenderer alloc] init];
                    owner->fallbackRenderer.muted = owner->player.muted;
                    owner->fallbackClock = [[AVSampleBufferRenderSynchronizer alloc] init];
                    [owner->fallbackClock addRenderer:owner->fallbackRenderer];
                    [owner->fallbackClock setRate:0 time:CMTimeMakeWithSeconds(owner->position, 1000000)];
                }
                [owner->fallbackRenderer enqueueSampleBuffer:sample];
                CFRelease(sample);
                owner->fallbackAudioQueued = YES;
                owner->fallbackAudioEnd = block.seconds + block.stereo.size() / (2.0 * block.sampleRate);
            }
            if (!owner->sourceHasVideo && (audioFailure ||
                (owner->fallbackAudioEOF && !owner->fallbackAudioQueued && !owner->fallbackAudioReady)))
            {
                [owner failWithDetail:audioFailure ?: @"No audio samples could be decoded."];
                return;
            }
            owner->fallbackAudioReady |= owner->fallbackAudioQueued;
            if (!owner->sourceHasVideo)
                owner->seeking = NO;
            [owner refreshDisplay];
        });
    });
}

- (void)advanceFallback
{
    const auto now = std::chrono::steady_clock::now();
    if (!requestedPlay || !active || !playbackAllowed || seeking || ended || ![self hasReadyItem])
    {
        fallbackClock.rate = 0;
        fallbackTick = {};
        return;
    }
    if (fallbackRenderer.status == AVQueuedSampleBufferRenderingStatusFailed)
    {
        if (!sourceHasVideo)
        {
            [self failWithDetail:fallbackRenderer.error.localizedDescription ?: @"Could not play preview audio."];
            return;
        }
        [self resetFallbackAudio];
        fallbackAudioEOF = YES;
    }
    if (!fallbackAudioEOF && !fallbackAudioPending && fallbackAudioEnd - position < 0.3)
        [self requestFallbackAudioAt:0 seek:NO];
    if (fallbackClock && fallbackAudioQueued)
    {
        if (!fallbackClock.rate && (fallbackAudioEOF || fallbackAudioEnd > position + 0.04))
            [fallbackClock setRate:1 time:CMTimeMakeWithSeconds(position, 1000000)];
        const double current = CMTimeGetSeconds([fallbackClock currentTime]);
        if (std::isfinite(current))
            position = finitePosition(current, duration);
        if (!fallbackAudioEOF && position >= fallbackAudioEnd)
            fallbackClock.rate = 0;
    }
    else if (!fallbackAudioPending && fallbackTick != std::chrono::steady_clock::time_point{})
        position = finitePosition(position + std::chrono::duration<double>(now - fallbackTick).count(), duration);
    fallbackTick = now;
    if (nextFallbackFrame && std::min(nextFallbackFrame->seconds, duration) <= position)
    {
        if (![self showFallbackFrame:nextFallbackFrame])
            return;
        nextFallbackFrame.reset();
    }
    if (fallbackEOF && position >= duration)
    {
        ended = YES;
        [self pause];
    }
    else if (!fallbackEOF && !fallbackPending && !nextFallbackFrame)
        [self requestFallbackFrameAt:position seek:NO];
}

- (void)failWithDetail:(NSString *)detail
{
    NSString *nativeIssue = nativePreviewIssue;
    NSString *failure = detail.length ? detail : @"Could not play this source.";
    [self closeCurrentItem];
    errorDetail = nativeIssue.length ?
        [NSString stringWithFormat:@"AVFoundation: %@\nFFmpeg: %@", nativeIssue, failure] : failure;
    if (self.reportFailure)
        self.reportFailure(CineDisplayUTF8(cine::previewFailureHeading(sourcePath)), errorDetail);
    [self refreshDisplay];
}

- (BOOL)hasReadyItem
{
    return !errorDetail && (fallbackDecoder || (!sourceHasVideo && fallbackAudioReady) ||
        (player.currentItem && player.currentItem.status == AVPlayerItemStatusReadyToPlay));
}

- (void)refreshDisplay
{
    if (invalidated)
        return;
    [self updatePolling];
    AVPlayerItem *item = player.currentItem;
    if (item && (item.status == AVPlayerItemStatusFailed || player.status == AVPlayerStatusFailed))
    {
        [self fail:item.error ?: player.error];
        return;
    }
    const BOOL ready = [self hasReadyItem];
    const BOOL showingVideo = ready && sourceHasVideo && (fallbackCancel ? fallbackPicture.image != nil :
        ((!sourceIsHEVC || nativeVideoPrimed) && display.readyForDisplay));
    // The opening frame must be at the requested position. Later scrubs
    // keep the current frame on screen while the next one is prepared.
    if (showingVideo && !initialSeek && !seeking)
        firstVideoFrameReady = YES;
    const BOOL opening = active && playbackAllowed && sourceReady && !errorDetail &&
        (item || fallbackCancel) && (!ready || (sourceHasVideo && !firstVideoFrameReady));
    if (opening)
    {
        NSString *label = text(cine::ui::tr("Opening preview…"));
        if (![loadingLabel.stringValue isEqualToString:label])
            loadingLabel.stringValue = label;
    }
    [self setLoadingVisible:opening];
    const BOOL surfaceVisible = (display.window.occlusionState & NSWindowOcclusionStateVisible) &&
        ![display isHiddenOrHasHiddenAncestor];
    using cine::macos::PreviewWait;
    auto wait = PreviewWait::None;
    if (active && playbackAllowed && surfaceVisible && item && !fallbackCancel)
    {
        if (!ready)
            wait = PreviewWait::Open;
        else if (seeking)
            wait = PreviewWait::Seek;
        else if (sourceHasVideo && !showingVideo && !initialSeek &&
            (requestedPlay || !firstVideoFrameReady || !nativeStillImage))
            wait = PreviewWait::Frame;
    }
    switch (startupWatchdog.poll(wait, std::chrono::steady_clock::now()))
    {
        case PreviewWait::Open:
            [self handleNativeFailure:@"Timed out opening the source."];
            return;
        case PreviewWait::Seek:
            [self handleNativeFailure:@"Timed out seeking to the requested position."];
            return;
        case PreviewWait::Frame:
            [self handleNativeFailure:@"No video frame reached the preview surface."];
            return;
        case PreviewWait::None:
            break;
    }
    if (ready && initialSeek && active && playbackAllowed)
    {
        [self seekToSeconds:position];
        return;
    }
    if (fallbackCancel)
    {
        [self advanceFallback];
        if (errorDetail)
            return;
    }
    else if (ready && requestedPlay && active && !initialSeek && !seeking && !ended)
    {
        const double current = CMTimeGetSeconds(player.currentTime);
        if (std::isfinite(current))
        {
            position = finitePosition(current, duration);
            if (nativeStillRequest && display.readyForDisplay && position > nativeStillPosition + 0.025)
                [self discardNativeStill];
        }
    }
    if (sourceID && ready && position != lastReportedPosition)
    {
        lastReportedPosition = position;
        if (self.positionHandler)
            self.positionHandler(sourceID, position);
    }

    const BOOL playable = ready && active && playbackAllowed;
    const BOOL showRetry = errorDetail.length && sourceReady;
    failureCaption.toolTip = showRetry ? errorDetail : nil;
    [failureCaption setAccessibilityHelp:failureCaption.toolTip];
    if (playButton.enabled != playable || timeline.enabled != playable)
        playButton.enabled = stopButton.enabled = previousButton.enabled = nextButton.enabled =
            timeline.enabled = playable;
    // GTK keeps Mute available whenever transport is available, including
    // silent clips. The preference also applies to the next source and to
    // a fallback audio renderer recreated after seeking.
    muteButton.enabled = playable;
    const BOOL retryAllowed = active && playbackAllowed;
    if (retryButton.enabled != retryAllowed)
        retryButton.enabled = retryAllowed;
    [self setRetryVisible:showRetry];

    NSString *transportTitle = text(cine::ui::tr(requestedPlay ? "Pause" : "Play"));
    if (![playButton.toolTip isEqualToString:transportTitle])
    {
        playButton.toolTip = transportTitle;
        [playButton setAccessibilityLabel:transportTitle];
        playButton.image = [NSImage imageWithSystemSymbolName:requestedPlay ? @"pause.fill" : @"play.fill"
            accessibilityDescription:nil];
        if (!playButton.image)
            playButton.title = transportTitle;
    }
    NSString *muteTitle = text(cine::ui::tr(player.muted ? "Unmute" : "Mute"));
    if (![muteButton.toolTip isEqualToString:muteTitle])
    {
        muteButton.title = muteTitle;
        muteButton.toolTip = muteTitle;
        [muteButton setAccessibilityLabel:muteTitle];
    }
    if (timeline.doubleValue != position)
        timeline.doubleValue = position;
    const auto time = cine::timecode(position) + " / " + cine::timecode(duration);
    NSString *displayedPosition = text(time);
    if (![positionLabel.stringValue isEqualToString:displayedPosition])
    {
        positionLabel.stringValue = displayedPosition;
        positionLabel.toolTip = displayedPosition;
    }

    NSImage *poster = nativeStillImage ?: sourcePoster;
    if (posterView.image != poster)
        posterView.image = poster;
    const BOOL hidePoster = !poster || (showingVideo && !nativeStillImage);
    if (posterView.hidden != hidePoster)
        posterView.hidden = hidePoster;
    const BOOL overlay = !posterView.hidden || showingVideo;
    if (messageBottom.active != overlay)
    {
        if (overlay)
        {
            messageCenter.active = NO;
            messageBottom.active = YES;
        }
        else
        {
            messageBottom.active = NO;
            messageCenter.active = YES;
        }
        message.drawsBackground = overlay;
        message.textColor = overlay ? NSColor.whiteColor : [NSColor colorWithWhite:0.8 alpha:1];
    }
    NSString *headline = nil;
    if (!sourceID)
        headline = text(cine::ui::tr("Select a source to preview"));
    else if (sourceLoading)
        headline = text(cine::ui::tr("Inspecting source…"));
    else if (!sourceReady)
        headline = text(cine::ui::tr("Source preview unavailable"));
    else if (showRetry || opening)
        headline = @"";
    else if (!sourceHasVideo)
        headline = text(cine::ui::tr("No video to display"));
    else if (!active || !playbackAllowed)
        headline = @"";
    else if (fallbackDecoder)
        headline = !fallbackAudioQueued && fallbackAudioEOF ? text(cine::ui::tr("Compatible preview · video only")) : @"";
    if (![message.stringValue isEqualToString:headline ?: @""])
    {
        message.stringValue = headline ?: @"";
        message.hidden = !headline.length;
    }
    message.toolTip = headline;
}

- (void)seekToSeconds:(double)seconds
{
    if (![self hasReadyItem])
        return;
    initialSeek = NO;
    const auto points = cine::macos::previewSeek(seconds, duration);
    const double target = points.playhead;
    const auto generation = ++seekGeneration;
    seeking = YES;
    ended = NO;
    position = target;
    if (fallbackCancel)
    {
        nextFallbackFrame.reset();
        fallbackTick = {};
        [self resetFallbackAudio];
        if (sourceHasAudio)
            [self requestFallbackAudioAt:points.decoderPosition seek:YES];
        else
            fallbackAudioEOF = YES;
        if (sourceHasVideo)
        {
            if (target == 0 && firstFrameImage)
                fallbackPicture.image = firstFrameImage;
            [self requestFallbackFrameAt:points.decoderPosition seek:YES];
        }
        [self refreshDisplay];
        return;
    }
    // Each scrub target starts its own deadline. A superseded seek should
    // not spend the next target's time budget.
    startupWatchdog = {};
    if (sourceHasVideo && ((!requestedPlay && target == 0) ||
        (sourceIsHEVC && (!firstVideoFrameReady || nativeStillRequest))))
        [self requestNativeStillAt:points.decoderPosition];
    else
        [self discardNativeStill];
    __weak MediaPreview *weakSelf = self;
    [player seekToTime:CMTimeMakeWithSeconds(points.decoderPosition, 60000) toleranceBefore:kCMTimeZero toleranceAfter:kCMTimeZero
        completionHandler:^(BOOL completed) {
            dispatch_async(dispatch_get_main_queue(), ^{
                MediaPreview *owner = weakSelf;
                if (!owner || owner->invalidated || owner->seekGeneration != generation)
                    return;
                owner->seeking = NO;
                if (!completed)
                {
                    [owner handleNativeFailure:@"Could not seek to the requested position."];
                    return;
                }
                owner->nativeVideoPrimed = YES;
                if (target >= owner->duration)
                    owner->ended = YES;
                if (owner->requestedPlay && owner->active && owner->playbackAllowed && !owner->ended)
                    [owner->player play];
                else if (owner->ended)
                    [owner pause];
                [owner refreshDisplay];
            });
        }];
    [self refreshDisplay];
}

- (void)pause
{
    if (!fallbackCancel && requestedPlay && !initialSeek && !seeking && !ended && [self hasReadyItem])
    {
        const double current = CMTimeGetSeconds(player.currentTime);
        if (std::isfinite(current))
            position = finitePosition(current, duration);
    }
    requestedPlay = NO;
    fallbackTick = {};
    fallbackClock.rate = 0;
    [player pause];
}

- (void)togglePlay:(id)sender
{
    if (!playButton.enabled)
        return;
    if (requestedPlay)
        [self pause];
    else
    {
        requestedPlay = YES;
        if (ended || position >= duration)
            [self seekToSeconds:0];
        else if (!seeking)
            [player play];
    }
    [self refreshDisplay];
}

- (void)stop:(id)sender
{
    if (!stopButton.enabled)
        return;
    [self pause];
    [self seekToSeconds:0];
}

- (void)step:(NSInteger)direction
{
    [self pause];
    // GTK steps the playhead by one nominal frame (40 ms without a
    // video frame rate), including on audio-only sources. Accumulate
    // repeated presses against our requested position, not AVPlayer's
    // potentially older currentTime while a seek is in flight.
    [self seekToSeconds:position + direction * frameStep];
}

- (void)previousFrame:(id)sender
{
    if (previousButton.enabled)
        [self step:-1];
}

- (void)nextFrame:(id)sender
{
    if (nextButton.enabled)
        [self step:1];
}

- (void)toggleMute:(id)sender
{
    if (muteButton.enabled)
    {
        player.muted = !player.muted;
        fallbackRenderer.muted = player.muted;
        [self refreshDisplay];
    }
}

- (void)seekSlider:(NSSlider *)sender
{
    if (!timeline.enabled)
        return;
    const double target = finitePosition(sender.doubleValue, duration);
    if (target != position)
        [self seekToSeconds:target];
}

- (void)retry:(id)sender
{
    if (retryRow.hidden || !retryButton.enabled)
        return;
    const unsigned target = sourceID;
    if (retryButton.window.firstResponder == retryButton && self.returnFocusToQueue)
        self.returnFocusToQueue();
    if (sourceID != target || invalidated || !active || !playbackAllowed || !sourceReady || !errorDetail.length)
        return;
    [self closeCurrentItem];
    [self createPlayer];
    [self openSourceIfNeeded];
    [self refreshDisplay];
}

- (void)openFailureLog:(id)sender
{
    if (errorDetail.length && self.showFailureLog)
        self.showFailureLog(CineDisplayUTF8(cine::previewFailureHeading(sourcePath)));
}

- (void)invalidate
{
    if (invalidated)
        return;
    invalidated = YES;
    [timer invalidate];
    timer = nil;
    [self closeCurrentItem];
    display.player = nil;
    for (NSControl *control in @[playButton, stopButton, previousButton, nextButton, muteButton, timeline, retryButton])
        control.enabled = NO;
    [self setRetryVisible:NO];
    [self setLoadingVisible:NO];
    self.positionHandler = nil;
    self.returnFocusToQueue = nil;
    self.reportFailure = nil;
    self.showFailureLog = nil;
}

- (void)dealloc
{
    // Also support a controller disposed without explicit shutdown.
    [timer invalidate];
    [self removeObservers];
    [player pause];
}
@end
