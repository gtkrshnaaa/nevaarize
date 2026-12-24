import os
import time


def write_all(data):
    view = memoryview(data)
    while view:
        try:
            written = os.write(1, view)
            view = view[written:]
        except BlockingIOError:
            time.sleep(0.001)


for _ in range(8):
    write_all(b"x" * 65536)
write_all(b"DONE\n")
