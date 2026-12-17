// platform/record on macOS: AVAssetWriter, H.264 in hardware and AAC, into an .mp4 file.
// Objective-C with ARC, like cocoa.m and renderer_metal.m; only platform/record.h sees it.
#include "platform/record.h"

#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>

#include <stdio.h>
#include <string.h>
#include <unistd.h>

struct PlatformVideo {
    AVAssetWriter *writer;
    AVAssetWriterInput *video, *audio;
    AVAssetWriterInputPixelBufferAdaptor *adaptor;
    CMAudioFormatDescriptionRef audio_format;
    u32 width, height, rate;
    u64 last_pts_ns;
    bool any_frame;
};

static void say(char *error, usize cap, const char *what, NSError *err) {
    if (err)
        snprintf(error, cap, "%s: %s", what, err.localizedDescription.UTF8String);
    else
        snprintf(error, cap, "%s", what);
}

bool platform_video_available(void) {
    return true;
}

static void release(PlatformVideo *v) {
    if (v->audio_format) CFRelease(v->audio_format);
    v->writer = nil;
    v->video = v->audio = nil;
    v->adaptor = nil;
    free(v);
}

PlatformVideo *platform_video_open(const char *path, u32 width, u32 height, u32 fps, bool audio,
                                   u32 rate, char *error, usize cap) {
    @autoreleasepool {
        PlatformVideo *v = calloc(1, sizeof *v);
        if (!v) return NULL;
        v->width = width;
        v->height = height;
        v->rate = rate;
        NSURL *url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path]];
        [[NSFileManager defaultManager] removeItemAtURL:url error:nil];
        NSError *err = nil;
        v->writer = [[AVAssetWriter alloc] initWithURL:url fileType:AVFileTypeMPEG4 error:&err];
        if (!v->writer) {
            say(error, cap, "cannot write the video", err);
            release(v);
            return NULL;
        }
        // Text and flat colours: a bit rate high enough that letters stay sharp. Little of it is
        // spent while nothing moves.
        double bits = (double)width * height * fps * 0.12;
        NSDictionary *compression = @{
            AVVideoAverageBitRateKey : @(MAX(bits, 2e6)),
            AVVideoExpectedSourceFrameRateKey : @(fps),
            AVVideoMaxKeyFrameIntervalDurationKey : @(4),
            AVVideoProfileLevelKey : AVVideoProfileLevelH264HighAutoLevel,
        };
        NSDictionary *settings = @{
            AVVideoCodecKey : AVVideoCodecTypeH264,
            AVVideoWidthKey : @(width),
            AVVideoHeightKey : @(height),
            AVVideoCompressionPropertiesKey : compression,
        };
        v->video = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo
                                                      outputSettings:settings];
        v->video.expectsMediaDataInRealTime = YES;
        NSDictionary *pixels = @{
            (id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA),
            (id)kCVPixelBufferWidthKey : @(width),
            (id)kCVPixelBufferHeightKey : @(height),
        };
        v->adaptor = [AVAssetWriterInputPixelBufferAdaptor
            assetWriterInputPixelBufferAdaptorWithAssetWriterInput:v->video
                                       sourcePixelBufferAttributes:pixels];
        if (![v->writer canAddInput:v->video]) {
            say(error, cap, "the encoder does not take a video of this size", nil);
            release(v);
            return NULL;
        }
        [v->writer addInput:v->video];
        if (audio) {
            AudioStreamBasicDescription pcm = {
                .mSampleRate = rate,
                .mFormatID = kAudioFormatLinearPCM,
                .mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked,
                .mBytesPerPacket = 2,
                .mFramesPerPacket = 1,
                .mBytesPerFrame = 2,
                .mChannelsPerFrame = 1,
                .mBitsPerChannel = 16,
            };
            if (CMAudioFormatDescriptionCreate(kCFAllocatorDefault, &pcm, 0, NULL, 0, NULL, NULL,
                                               &v->audio_format) != noErr) {
                say(error, cap, "cannot describe the microphone's audio", nil);
                release(v);
                return NULL;
            }
            NSDictionary *aac = @{
                AVFormatIDKey : @(kAudioFormatMPEG4AAC),
                AVSampleRateKey : @(rate),
                AVNumberOfChannelsKey : @1,
                AVEncoderBitRateKey : @(rate >= 32000 ? 96000 : 48000),
            };
            v->audio = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio
                                                          outputSettings:aac];
            v->audio.expectsMediaDataInRealTime = YES;
            if (![v->writer canAddInput:v->audio]) {
                say(error, cap, "the encoder does not take the microphone's audio", nil);
                release(v);
                return NULL;
            }
            [v->writer addInput:v->audio];
        }
        if (![v->writer startWriting]) {
            say(error, cap, "cannot start the video", v->writer.error);
            release(v);
            return NULL;
        }
        [v->writer startSessionAtSourceTime:kCMTimeZero];
        return v;
    }
}

// Waits for an input to take more, as a real-time input soon does; false when the writer
// failed or it does not within two seconds.
static bool ready(PlatformVideo *v, AVAssetWriterInput *input) {
    for (int i = 0; i < 2000; i++) {
        if (v->writer.status != AVAssetWriterStatusWriting) return false;
        if (input.readyForMoreMediaData) return true;
        usleep(1000);
    }
    return false;
}

static CMTime time_of(u64 ns) {
    return CMTimeMake((int64_t)(ns / 1000), 1000000);
}

bool platform_video_frame(PlatformVideo *v, const u8 *bgra, u64 pts_ns, char *error, usize cap) {
    @autoreleasepool {
        if (v->any_frame && pts_ns <= v->last_pts_ns) return true; // nothing to show it for
        if (!ready(v, v->video)) {
            say(error, cap, "the encoder stopped taking frames", v->writer.error);
            return false;
        }
        CVPixelBufferRef buffer = NULL;
        if (!v->adaptor.pixelBufferPool ||
            CVPixelBufferPoolCreatePixelBuffer(NULL, v->adaptor.pixelBufferPool, &buffer) !=
                kCVReturnSuccess) {
            say(error, cap, "no memory for a frame", nil);
            return false;
        }
        CVPixelBufferLockBaseAddress(buffer, 0);
        u8 *base = CVPixelBufferGetBaseAddress(buffer);
        usize stride = CVPixelBufferGetBytesPerRow(buffer), row = (usize)v->width * 4;
        for (u32 y = 0; y < v->height; y++) memcpy(base + y * stride, bgra + y * row, row);
        CVPixelBufferUnlockBaseAddress(buffer, 0);
        BOOL ok = [v->adaptor appendPixelBuffer:buffer withPresentationTime:time_of(pts_ns)];
        CVPixelBufferRelease(buffer);
        if (!ok) {
            say(error, cap, "the encoder refused a frame", v->writer.error);
            return false;
        }
        v->last_pts_ns = pts_ns;
        v->any_frame = true;
        return true;
    }
}

bool platform_video_audio(PlatformVideo *v, const i16 *samples, usize n, u64 at, char *error,
                          usize cap) {
    if (!v->audio || !n) return true;
    @autoreleasepool {
        if (!ready(v, v->audio)) {
            say(error, cap, "the encoder stopped taking audio", v->writer.error);
            return false;
        }
        CMBlockBufferRef block = NULL;
        usize bytes = n * 2;
        if (CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault, NULL, bytes,
                                               kCFAllocatorDefault, NULL, 0, bytes, 0,
                                               &block) != kCMBlockBufferNoErr ||
            CMBlockBufferReplaceDataBytes(samples, block, 0, bytes) != kCMBlockBufferNoErr) {
            if (block) CFRelease(block);
            say(error, cap, "no memory for the audio", nil);
            return false;
        }
        CMSampleBufferRef sample = NULL;
        OSStatus status = CMAudioSampleBufferCreateReadyWithPacketDescriptions(
            kCFAllocatorDefault, block, v->audio_format, (CMItemCount)n,
            CMTimeMake((int64_t)at, (int32_t)v->rate), NULL, &sample);
        CFRelease(block);
        if (status != noErr) {
            say(error, cap, "cannot hand over the audio", nil);
            return false;
        }
        BOOL ok = [v->audio appendSampleBuffer:sample];
        CFRelease(sample);
        if (!ok) {
            say(error, cap, "the encoder refused the audio", v->writer.error);
            return false;
        }
        return true;
    }
}

bool platform_video_finish(PlatformVideo *v, u64 end_ns, char *error, usize cap) {
    bool ok;
    @autoreleasepool {
        [v->video markAsFinished];
        if (v->audio) [v->audio markAsFinished];
        [v->writer endSessionAtSourceTime:time_of(MAX(end_ns, v->last_pts_ns))];
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        [v->writer finishWritingWithCompletionHandler:^{
          dispatch_semaphore_signal(done);
        }];
        dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 60 * NSEC_PER_SEC));
        ok = v->writer.status == AVAssetWriterStatusCompleted;
        if (!ok) say(error, cap, "cannot finish the video", v->writer.error);
    }
    release(v);
    return ok;
}
