#import <Foundation/Foundation.h>
#import <IOSurface/IOSurfaceRef.h>
#import <Metal/Metal.h>
#include <dlfcn.h>
#include <objc/message.h>
#include <string.h>
#include <unistd.h>

static int layout(id<MTLDevice> device, id<MTLCommandQueue> queue, id<MTLComputePipelineState> paint,
                  id<MTLComputePipelineState> probe, unsigned row, unsigned offset, void *data,
                  bool negative) {
    const size_t bytes = 16384;
    memset(data, 0x5a, bytes);
    uint16_t *initial = data;
    for (unsigned y = 0; y < 5; y++)
        for (unsigned x = 0; x < 17; x++) {
            size_t i = (offset + y * row + x * 4) / 2;
            initial[i] = 0x3c00;
            initial[i + 1] = 0x4000;
        }
    NSMutableData *expected = [NSMutableData dataWithBytes:data length:bytes];
    uint16_t *expectedPixels = expected.mutableBytes;
    for (unsigned y = 1; y < 4; y++)
        for (unsigned x = 2; x < 15; x++) {
            _Float16 pair[2] = {(_Float16)(x + 1), (_Float16)(y + 33)};
            memcpy(&expectedPixels[(offset + y * row + x * 4) / 2], pair, 4);
        }
    NSDictionary *properties = @{
        @"IOSurfaceAddress" : @((uintptr_t)data),
        @"IOSurfaceWidth" : @17,
        @"IOSurfaceHeight" : @5,
        @"IOSurfaceBytesPerRow" : @(row),
        @"IOSurfaceBytesPerElement" : @4,
        @"IOSurfaceOffset" : @(offset),
        @"IOSurfaceAllocSize" : @(bytes),
        @"IOSurfacePixelFormat" : @(0x32433068)
    };
    id owner __attribute__((objc_precise_lifetime)) =
        CFBridgingRelease(IOSurfaceCreate((__bridge CFDictionaryRef)properties));
    IOSurfaceRef surface = (__bridge IOSurfaceRef)owner;
    if (!surface || IOSurfaceGetBaseAddress(surface) != (uint8_t *)data + offset) {
        puts("surface layout unavailable");
        return 2;
    }
    MTLTextureDescriptor *desc =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRG16Float
                                                           width:17
                                                          height:5
                                                       mipmapped:NO];
    /* Create the reader first so adding write usage produces a second wrapper. */
    desc.storageMode = MTLStorageModeShared;
    desc.usage = MTLTextureUsageShaderRead;
    id<MTLTexture> reader = [device newTextureWithDescriptor:desc iosurface:surface plane:0];
    desc.usage = MTLTextureUsageShaderWrite;
    id<MTLTexture> writer = [device newTextureWithDescriptor:desc iosurface:surface plane:0];
    id<MTLBuffer> values = [device newBufferWithLength:340 options:MTLResourceStorageModeShared];
    printf("objects: row=%u offset=%u writer=%d reader=%d same=%d values=%d\n", row, offset, writer != nil,
           reader != nil, writer == reader, values != nil);
    if (!writer || !reader || writer == reader || !values)
        return 2;
    id<MTLCommandBuffer> command = [queue commandBuffer];
    if (!negative) {
        id<MTLComputeCommandEncoder> encoder = [command computeCommandEncoder];
        [encoder setComputePipelineState:paint];
        [encoder setTexture:writer atIndex:0];
        [encoder dispatchThreadgroups:MTLSizeMake(17, 5, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
        [encoder endEncoding];
    }
    id<MTLComputeCommandEncoder> encoder = [command computeCommandEncoder];
    [encoder setComputePipelineState:probe];
    [encoder setTexture:reader atIndex:0];
    [encoder setBuffer:values offset:0 atIndex:0];
    [encoder dispatchThreadgroups:MTLSizeMake(17, 5, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
    [encoder endEncoding];
    [command commit];
    [command waitUntilCompleted];
    printf("command row=%u status=%lu error=%ld\n", row, (unsigned long)command.status,
           (long)command.error.code);
    if (command.status != MTLCommandBufferStatusCompleted || command.error)
        return 2;
    unsigned wrong = 0, writeback = 0, guard = 0;
    for (unsigned y = 0; y < 5; y++)
        for (unsigned x = 0; x < 17; x++) {
            unsigned i = offset + y * row + x * 4;
            wrong +=
                memcmp((uint8_t *)values.contents + (y * 17 + x) * 4, (uint8_t *)expectedPixels + i, 4) != 0;
            writeback += memcmp((uint8_t *)data + i, (uint8_t *)expectedPixels + i, 4) != 0;
        }
    for (unsigned i = 0; i < bytes; i++)
        if (i < offset || i >= offset + 5 * row || (i - offset) % row >= 17 * 4)
            guard += ((uint8_t *)data)[i] != 0x5a;
    printf("row=%u offset=%u pixels=85 read_mismatch=%u backing_mismatch=%u guard_mismatch=%u\n", row, offset,
           wrong, writeback, guard);

    return wrong || writeback || guard ? 1 : 0;
}
int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc < 2 || argc > 3 || (argc == 3 && strcmp(argv[2], "--skip-write"))) {
            fputs("usage: iosurface-alias METALLIB [--skip-write]\n", stderr);
            return 2;
        }
        alarm(20);
        setvbuf(stdout, NULL, _IONBF, 0);
        id<MTLDevice> device = nil;
#if TARGET_OS_IOS
        if (!dlopen("/annibale/lib/libannibalemetal.dylib", RTLD_NOW | RTLD_LOCAL))
            return 2;
        Class cls = NSClassFromString(@"AnnibaleMetalDevice");
        SEL init = NSSelectorFromString(@"initWithAcceleratorPort:");
        if (!cls || ![cls instancesRespondToSelector:init])
            return 2;
        device = ((id (*)(id, SEL, uint32_t))objc_msgSend)([cls alloc], init, 0);
#else
        device = MTLCreateSystemDefaultDevice();
#endif
        if (!device)
            return 2;
        NSData *libraryData = [NSData dataWithContentsOfFile:[NSString stringWithUTF8String:argv[1]]];
        if (!libraryData.length)
            return 2;
        dispatch_data_t blob = dispatch_data_create(libraryData.bytes, libraryData.length, NULL,
                                                    DISPATCH_DATA_DESTRUCTOR_DEFAULT);
        NSError *error = nil;
        id<MTLLibrary> library = [device newLibraryWithData:blob error:&error];
        if (!library)
            return 2;
        id<MTLComputePipelineState> writePipeline =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"paint"] error:&error];
        id<MTLComputePipelineState> readPipeline =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"probe"] error:&error];
        id<MTLCommandQueue> queue = [device newCommandQueue];
        if (!writePipeline || !readPipeline || !queue)
            return 2;
        /* Device texture caches may retain an IOSurface after the local references are released. */
        static _Alignas(16384) unsigned char storage[2][16384];
        int first = layout(device, queue, writePipeline, readPipeline, 128, 64, storage[0], argc == 3);
        int second = layout(device, queue, writePipeline, readPipeline, 256, 128, storage[1], argc == 3);
        return first > second ? first : second;
    }
}
