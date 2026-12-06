#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <dlfcn.h>
#include <objc/message.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc != 4) {
            fputs("clear-pass <metallib> clear|load small|large\n", stderr);
            return 2;
        }
        bool clear = strcmp(argv[2], "clear") == 0, large = strcmp(argv[3], "large") == 0;
        if ((!clear && strcmp(argv[2], "load")) || (!large && strcmp(argv[3], "small")))
            return 2;
        size_t width = large ? 1216 : 64, height = large ? 1536 : 64;
        size_t inner = 16, x0 = (width - inner) / 2, y0 = (height - inner) / 2;
        id<MTLDevice> device;
#if TARGET_OS_IOS
        setenv("ANNIBALE_PASS_TIMES", "1", 0);
        setenv("FD_GPU_TRACEPOINT", "-all,+render_pass,+draw_ib,+tile_loads,+tile_stores", 0);
        if (!dlopen("/annibale/lib/libannibalemetal.dylib", RTLD_NOW | RTLD_LOCAL))
            return 2;
        Class deviceClass = NSClassFromString(@"AnnibaleMetalDevice");
        SEL initializer = NSSelectorFromString(@"initWithAcceleratorPort:");
        if (!deviceClass || ![deviceClass instancesRespondToSelector:initializer])
            return 2;
        device = ((id (*)(id, SEL, uint32_t))objc_msgSend)([deviceClass alloc], initializer, 0);
#else
        device = MTLCreateSystemDefaultDevice();
#endif
        if (!device)
            return 2;
        NSError *error = nil;
        NSData *data = [NSData dataWithContentsOfFile:[NSString stringWithUTF8String:argv[1]]];
        if (!data.length)
            return 2;
        dispatch_data_t bytes =
            dispatch_data_create(data.bytes, data.length, NULL, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
        id<MTLLibrary> library = [device newLibraryWithData:bytes error:&error];
        dispatch_release(bytes);
        MTLRenderPipelineDescriptor *pipelineDescriptor = [MTLRenderPipelineDescriptor new];
        pipelineDescriptor.vertexFunction = [library newFunctionWithName:@"pass_vertex"];
        pipelineDescriptor.fragmentFunction = [library newFunctionWithName:@"pass_pixel"];
        pipelineDescriptor.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
        id<MTLRenderPipelineState> pipeline = [device newRenderPipelineStateWithDescriptor:pipelineDescriptor
                                                                                     error:&error];
        if (!pipeline) {
            fprintf(stderr, "pipeline: %s\n", error.description.UTF8String);
            return 2;
        }
        id<MTLCommandQueue> queue = [device newCommandQueue];
        MTLTextureDescriptor *descriptor =
            [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                               width:width
                                                              height:height
                                                           mipmapped:NO];
        descriptor.storageMode = MTLStorageModeShared;
        descriptor.usage = MTLTextureUsageRenderTarget;
        id<MTLTexture> target = [device newTextureWithDescriptor:descriptor];
        if (!target || !queue)
            return 2;
        NSMutableData *storage = [NSMutableData dataWithLength:width * height * 4];
        uint8_t *pixels = storage.mutableBytes;
        for (size_t i = 0; i < width * height; i++) {
            pixels[4 * i + 2] = 255;
            pixels[4 * i + 3] = 255;
        }
        [target replaceRegion:MTLRegionMake2D(0, 0, width, height)
                  mipmapLevel:0
                    withBytes:pixels
                  bytesPerRow:width * 4];
        printf("begin action=%s size=%zux%zu scissor=%zu\n", argv[2], width, height, inner);
        fflush(stdout);
        for (int passIndex = 0; passIndex < 40; passIndex++)
            @autoreleasepool {
                MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
                pass.colorAttachments[0].texture = target;
                pass.colorAttachments[0].loadAction = clear ? MTLLoadActionClear : MTLLoadActionLoad;
                pass.colorAttachments[0].storeAction = MTLStoreActionStore;
                pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, (passIndex % 2) ? 1 : 0, 1);
                id<MTLCommandBuffer> command = [queue commandBuffer];
                id<MTLRenderCommandEncoder> encoder = [command renderCommandEncoderWithDescriptor:pass];
                if (!encoder)
                    return 2;
                [encoder setRenderPipelineState:pipeline];
                [encoder setScissorRect:(MTLScissorRect){x0, y0, inner, inner}];
                [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                [encoder endEncoding];
                [command commit];
                [command waitUntilCompleted];
                if (command.status != MTLCommandBufferStatusCompleted || command.error)
                    return 2;
#if TARGET_OS_IOS
                // Cross one five-second driver timestamp reporting interval at low duty cycle.
                usleep(150000);
#endif
            }
        [target getBytes:pixels
             bytesPerRow:width * 4
              fromRegion:MTLRegionMake2D(0, 0, width, height)
             mipmapLevel:0];
        size_t failures = 0;
        for (size_t y = 0; y < height; y++)
            for (size_t x = 0; x < width; x++) {
                bool inside = x >= x0 && x < x0 + inner && y >= y0 && y < y0 + inner;
                uint8_t expected[] = {!inside && clear ? 255 : 0, inside ? 255 : 0,
                                      !inside && !clear ? 255 : 0, 255};
                if (memcmp(pixels + 4 * (y * width + x), expected, 4))
                    failures++;
            }
        printf("end action=%s size=%zux%zu passes=40 pixels=%zu failures=%zu\n", argv[2], width, height,
               width * height, failures);
        return failures ? 1 : 0;
    }
}
