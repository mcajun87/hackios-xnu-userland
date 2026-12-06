#!/usr/bin/env python3
"""Read back input26 light events with the host's IOKit field accessors."""
from pathlib import Path
import subprocess
import sys
import tempfile

if sys.platform != "darwin":
    print("SKIP: requires Darwin IOKit")
    sys.exit(77)

services = Path(__file__).resolve().parents[2] / "userland/src/services"
check = r'''
#define main input26_main
#include "input26_service.c"
#undef main
#include <assert.h>

extern CFIndex IOHIDEventGetIntegerValue(IOHIDEventRef, uint32_t);
extern double IOHIDEventGetFloatValue(IOHIDEventRef, uint32_t);
extern uint64_t IOHIDEventGetTimeStamp(IOHIDEventRef);

int main(void)
{
    const uint32_t readings[] = { 0, 1, 123, 100000 };
    for (size_t i = 0; i < sizeof(readings) / sizeof(readings[0]); i++) {
        uint32_t lux = readings[i];
        IOHIDEventRef event = create_als_event(71, lux, 456, 17);
        assert(event && IOHIDEventGetTimeStamp(event) == 71);
        assert(IOHIDEventGetIntegerValue(event, 0xc0000) == lux);
        assert(IOHIDEventGetIntegerValue(event, 0xc0001) == 456);
        assert(IOHIDEventGetIntegerValue(event, 0xc0002) == 17);
        assert(IOHIDEventGetFloatValue(event, 0xc000b) == lux);
        assert(IOHIDEventGetFloatValue(event, 0xc000a) == 0);
        CFRelease(event);
    }
    return 0;
}
'''

with tempfile.TemporaryDirectory(prefix="input26-als-fields-") as tmp:
    src = Path(tmp) / "fields.c"
    exe = src.with_suffix("")
    src.write_text(check)
    subprocess.run(["cc", "-Os", "-fblocks", "-I", str(services), "-Wl,-dead_strip",
                    "-Wl,-undefined,dynamic_lookup", "-framework", "CoreFoundation", "-framework",
                    "IOKit", str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("PASS: IOKit light event timestamp, level, raw channels and illuminance in lux")
