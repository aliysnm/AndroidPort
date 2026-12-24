import os
import sqlite3
import sys


def main():
    file_path = sys.argv[1]
    if not os.path.exists(file_path):
        return
    db = sqlite3.connect(file_path, timeout=10)
    with db:
        db.execute("UPDATE system SET value = '2147483647' WHERE name = 'screen_off_timeout'")
    db.close()


if __name__ == "__main__":
    main()
