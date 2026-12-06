/* Odd 4:2:0 planes use ceiling division for the chroma width and height. */
static IOSurfaceRef make_custom_planar(unsigned fourcc, unsigned w0, unsigned h0, unsigned e0, unsigned r0,
                                       unsigned o0, unsigned w1, unsigned h1, unsigned e1, unsigned r1,
                                       unsigned o1, unsigned alloc_size) {
    NSDictionary *properties = @{
        (id)kIOSurfaceWidth : @(w0),
        (id)kIOSurfaceHeight : @(h0),
        (id)kIOSurfaceBytesPerElement : @(e0),
        (id)kIOSurfaceBytesPerRow : @(r0),
        (id)kIOSurfacePixelFormat : @(fourcc),
        (id)kIOSurfaceAllocSize : @(alloc_size),
        (id)kIOSurfacePlaneInfo : @[
            @{
                (id)kIOSurfacePlaneWidth : @(w0),
                (id)kIOSurfacePlaneHeight : @(h0),
                (id)kIOSurfacePlaneBytesPerElement : @(e0),
                (id)kIOSurfacePlaneBytesPerRow : @(r0),
                (id)kIOSurfacePlaneOffset : @(o0),
                (id)kIOSurfacePlaneSize : @(r0 * h0)
            },
            @{
                (id)kIOSurfacePlaneWidth : @(w1),
                (id)kIOSurfacePlaneHeight : @(h1),
                (id)kIOSurfacePlaneBytesPerElement : @(e1),
                (id)kIOSurfacePlaneBytesPerRow : @(r1),
                (id)kIOSurfacePlaneOffset : @(o1),
                (id)kIOSurfacePlaneSize : @(r1 * h1)
            }
        ]
    };
    return IOSurfaceCreate((CFDictionaryRef)properties);
}

static uint16_t value(unsigned x, unsigned y, unsigned c, bool ten) {
    return ten ? ((x * 37 + y * 97 + c * 233 + 79) % 1024) << 6 : (x * 11 + y * 29 + c * 61 + 19) % 256;
}
static int check_odd_planes(id<MTLDevice> dev, id<MTLCommandQueue> queue, bool ten) {
    const unsigned W[] = {65, 33}, H[] = {9, 5}, stride[] = {192, 256}, off[] = {128, 4096};
    unsigned unit = ten ? 2 : 1;
    IOSurfaceRef sf = make_custom_planar(ten ? 'x420' : '420v', W[0], H[0], unit, stride[0], off[0], W[1],
                                         H[1], unit * 2, stride[1], off[1], 8192);
    if (!sf) {
        puts("surface creation failed");
        return 2;
    }
    CVPixelBufferRef cv = NULL;
    CVReturn cvcode = CVPixelBufferCreateWithIOSurface(NULL, sf, NULL, &cv);
    if (cvcode || !cv) {
        printf("CVPixelBufferCreateWithIOSurface status=%d\n", cvcode);
        CFRelease(sf);
        return 2;
    }
    size_t size = IOSurfaceGetAllocSize(sf);
    uint8_t *base = IOSurfaceGetBaseAddress(sf);
    if (!base || size < 8192 || size > 1048576 || CVPixelBufferGetPlaneCount(cv) != 2) {
        CFRelease(cv);
        CFRelease(sf);
        return 2;
    }
    memset(base, 0x5a, size);
    NSMutableData *expected = [NSMutableData dataWithLength:size];
    memset(expected.mutableBytes, 0x5a, size);
    int result = 0;
    for (unsigned i = 0; i < 2; i++) {
        size_t w = CVPixelBufferGetWidthOfPlane(cv, i), h = CVPixelBufferGetHeightOfPlane(cv, i),
               r = CVPixelBufferGetBytesPerRowOfPlane(cv, i);
        unsigned bpp = (i + 1) * unit;
        printf("format=%s plane=%u dims=%zux%zu stride=%zu offset=%u bpp=%u\n", ten ? "P010" : "NV12", i, w,
               h, r, off[i], bpp);
        if (w != W[i] || h != H[i] || r != stride[i]) {
            result = 2;
            break;
        }
        MTLPixelFormat format = ten ? (i ? MTLPixelFormatRG16Unorm : MTLPixelFormatR16Unorm)
                                    : (i ? MTLPixelFormatRG8Unorm : MTLPixelFormatR8Unorm);
        MTLTextureDescriptor *td =
            [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:w height:h mipmapped:NO];
        td.storageMode = MTLStorageModeShared;
        td.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
        id<MTLTexture> tex = [dev newTextureWithDescriptor:td iosurface:sf plane:i];
        id<MTLTexture> seed = [dev newTextureWithDescriptor:td], read = [dev newTextureWithDescriptor:td];
        if (!tex || !seed || !read) {
            puts("texture creation failed");
            [read release];
            [seed release];
            [tex release];
            result = 2;
            break;
        }
        NSMutableData *src = [NSMutableData dataWithLength:w * h * bpp],
                      *dst = [NSMutableData dataWithLength:w * h * bpp];
        for (unsigned y = 0; y < h; y++)
            for (unsigned x = 0; x < w; x++)
                for (unsigned c = 0; c <= i; c++) {
                    uint16_t v = value(x, y, c, ten);
                    memcpy((uint8_t *)src.mutableBytes + (y * w + x) * bpp + c * unit, &v, unit);
                    memcpy((uint8_t *)expected.mutableBytes + off[i] + y * r + x * bpp + c * unit, &v, unit);
                }
        MTLRegion region = MTLRegionMake2D(0, 0, w, h);
        [seed replaceRegion:region mipmapLevel:0 withBytes:src.bytes bytesPerRow:w * bpp];
        for (unsigned op = 0; op < 2; op++) {
            id<MTLCommandBuffer> cb = [queue commandBuffer];
            id<MTLBlitCommandEncoder> enc = [cb blitCommandEncoder];
            [enc copyFromTexture:(op ? tex : seed)
                      sourceSlice:0
                      sourceLevel:0
                     sourceOrigin:MTLOriginMake(0, 0, 0)
                       sourceSize:MTLSizeMake(w, h, 1)
                        toTexture:(op ? read : tex)destinationSlice:0
                 destinationLevel:0
                destinationOrigin:MTLOriginMake(0, 0, 0)];
            [enc endEncoding];
            [cb commit];
            [cb waitUntilCompleted];
            printf("plane=%u operation=%s status=%lu error=%ld\n", i, op ? "read" : "write",
                   (unsigned long)cb.status, (long)cb.error.code);
            if (cb.status != MTLCommandBufferStatusCompleted || cb.error) {
                result = 2;
                break;
            }
        }
        if (result == 2) {
            [read release];
            [seed release];
            [tex release];
            break;
        }
        [read getBytes:dst.mutableBytes bytesPerRow:w * bpp fromRegion:region mipmapLevel:0];
        unsigned px = 0, back = 0, right = 0, bottom = 0;
        for (unsigned y = 0; y < h; y++)
            for (unsigned x = 0; x < w; x++) {
                const uint8_t *want = (uint8_t *)src.bytes + (y * w + x) * bpp;
                bool bad = memcmp((uint8_t *)dst.bytes + (y * w + x) * bpp, want, bpp) != 0;
                px += bad;
                right += bad && x == w - 1;
                bottom += bad && y == h - 1;
                back += memcmp(base + off[i] + y * r + x * bpp, want, bpp) != 0;
            }
        unsigned last = 0;
        memcpy(&last, (uint8_t *)dst.bytes + (w * h - 1) * bpp, bpp);
        printf("plane=%u pixels=%zu read_errors=%u backing_errors=%u right_errors=%u/%zu "
               "bottom_errors=%u/%zu corner=%08x\n",
               i, w * h, px, back, right, h, bottom, w, last);
        if (px || back)
            result = 1;
        [read release];
        [seed release];
        [tex release];
    }
    unsigned guard = 0;
    for (size_t k = 0; k < size; k++) {
        bool active = false;
        for (unsigned i = 0; i < 2; i++)
            active |= k >= off[i] && k < off[i] + stride[i] * H[i] &&
                      (k - off[i]) % stride[i] < W[i] * (i + 1) * unit;
        if (!active)
            guard += base[k] != 0x5a;
    }
    printf("format=%s guard_errors=%u\n", ten ? "P010" : "NV12", guard);
    CFRelease(cv);
    CFRelease(sf);
    return guard ? 1 : result;
}
