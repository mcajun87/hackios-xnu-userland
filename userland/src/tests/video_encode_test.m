/* Encode a second of synthetic NV12 in memory. The reported ID belongs to this process's session. */
#import <Foundation/Foundation.h>
#import <VideoToolbox/VideoToolbox.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum { Width = 160, Height = 96, Frames = 12 };

struct Output {
    atomic_uint frames;
    atomic_uint errors;
    atomic_int first_error;
};

static void encoded(void *context, void *source, OSStatus status, VTEncodeInfoFlags flags,
                    CMSampleBufferRef sample)
{
    (void)source;
    struct Output *output = context;
    if (status || (flags & kVTEncodeInfo_FrameDropped) || !sample ||
        !CMSampleBufferDataIsReady(sample) || !CMSampleBufferGetTotalSampleSize(sample)) {
        atomic_fetch_add(&output->errors, 1);
        if (status) {
            int initial = 0;
            atomic_compare_exchange_strong(&output->first_error, &initial, status);
        }
    } else {
        atomic_fetch_add(&output->frames, 1);
    }
}

static void report_encoder(VTCompressionSessionRef session)
{
    CFTypeRef encoder = NULL, hardware = NULL;
    OSStatus encoder_status = VTSessionCopyProperty(session, kVTCompressionPropertyKey_EncoderID, NULL, &encoder);
    OSStatus hardware_status = VTSessionCopyProperty(session, kVTCompressionPropertyKey_UsingHardwareAcceleratedVideoEncoder,
                                                       NULL, &hardware);
    NSString *name = encoder && CFGetTypeID(encoder) == CFStringGetTypeID() ? (__bridge NSString *)encoder : nil;
    const char *acceleration = hardware_status || !hardware ? "unknown" :
        (CFEqual(hardware, kCFBooleanTrue) ? "yes" : "no");
    printf("encoder_status=%d encoder=%s hardware_status=%d hardware=%s\n",
           (int)encoder_status, name.UTF8String ?: "unknown", (int)hardware_status, acceleration);
    if (encoder) CFRelease(encoder);
    if (hardware) CFRelease(hardware);
}

static OSStatus submit_frame(VTCompressionSessionRef session, unsigned index)
{
    CVPixelBufferPoolRef pool = VTCompressionSessionGetPixelBufferPool(session);
    if (!pool) return kCVReturnInvalidPixelBufferAttributes;
    CVPixelBufferRef frame = NULL;
    CVReturn status = CVPixelBufferPoolCreatePixelBuffer(NULL, pool, &frame);
    if (status) return status;
    if (CVPixelBufferGetPixelFormatType(frame) != kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange ||
        CVPixelBufferGetPlaneCount(frame) != 2) {
        CVPixelBufferRelease(frame);
        return kCVReturnInvalidPixelFormat;
    }
    status = CVPixelBufferLockBaseAddress(frame, 0);
    if (!status) {
        for (size_t plane = 0; plane < 2; plane++) {
            size_t size = CVPixelBufferGetBytesPerRowOfPlane(frame, plane) * CVPixelBufferGetHeightOfPlane(frame, plane);
            memset(CVPixelBufferGetBaseAddressOfPlane(frame, plane), plane ? 128 : 16 + 12 * index, size);
        }
        status = CVPixelBufferUnlockBaseAddress(frame, 0);
    }
    if (!status) {
        status = VTCompressionSessionEncodeFrame(session, frame, CMTimeMake(index, Frames),
                                                 CMTimeMake(1, Frames), NULL, NULL, NULL);
    }
    CVPixelBufferRelease(frame);
    return status;
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        if (argc != 2 || (strcmp(argv[1], "avc1") && strcmp(argv[1], "hvc1"))) {
            fputs("usage: video_encode_test avc1|hvc1\n", stderr);
            return 2;
        }
        alarm(15);
        setvbuf(stdout, NULL, _IONBF, 0);
        CMVideoCodecType codec = strcmp(argv[1], "avc1") == 0 ? kCMVideoCodecType_H264 : kCMVideoCodecType_HEVC;
        NSDictionary *attributes = @{
            (id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
            (id)kCVPixelBufferIOSurfacePropertiesKey: @{}
        };
        struct Output output = {0};
        VTCompressionSessionRef session = NULL;
        OSStatus status = VTCompressionSessionCreate(NULL, Width, Height, codec, NULL,
            (__bridge CFDictionaryRef)attributes, NULL, encoded, &output, &session);
        printf("create=%d\n", (int)status);
        if (status || !session) return 1;
        report_encoder(session);
        status = VTCompressionSessionPrepareToEncodeFrames(session);
        printf("prepare=%d\n", (int)status);
        unsigned accepted = 0;
        while (!status && accepted < Frames) {
            status = submit_frame(session, accepted);
            if (!status) accepted++;
        }
        OSStatus drained = VTCompressionSessionCompleteFrames(session, kCMTimeInvalid);
        VTCompressionSessionInvalidate(session);
        CFRelease(session);
        printf("submit=%d accepted=%u drain=%d frames=%u errors=%u first_error=%d\n", (int)status, accepted,
               (int)drained, atomic_load(&output.frames), atomic_load(&output.errors), atomic_load(&output.first_error));
        return status || drained || accepted != Frames || output.frames != Frames || output.errors ? 1 : 0;
    }
}
