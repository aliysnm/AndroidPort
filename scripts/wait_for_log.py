import re
import sys
import time


def main():
    file_ops, pattern, sure = sys.argv[1], sys.argv[2], float(sys.argv[3])
    deadline = time.time() + sure
    time.sleep(3)
    while time.time() < deadline:
        try:
            with open(file_ops, encoding="utf-8", errors="replace") as f:
                if re.search(pattern, f.read()):
                    return 0
        except OSError:
            pass
        time.sleep(2)
    return 1


if __name__ == "__main__":
    sys.exit(main())
