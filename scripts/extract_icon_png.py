#!/usr/bin/env python3
import os
import sys
import zipfile


def main():
    if len(sys.argv) != 3:
        sys.exit(1)
    apk_path, dest_png = sys.argv[1], sys.argv[2]
    candidates = [
        'res/mipmap-xxhdpi/sym_def_app_icon.png',
        'res/mipmap-xhdpi/sym_def_app_icon.png',
        'res/mipmap-hdpi/sym_def_app_icon.png',
        'res/drawable-xxhdpi/sym_def_app_icon.png',
        'res/drawable-xhdpi/sym_def_app_icon.png',
    ]
    os.makedirs(os.path.dirname(os.path.abspath(dest_png)), exist_ok=True)
    with zipfile.ZipFile(apk_path, 'r') as zf:
        names = set(zf.namelist())
        for c in candidates:
            if c in names:
                with open(dest_png, 'wb') as out:
                    out.write(zf.read(c))
                return
    sys.exit(1)


if __name__ == '__main__':
    main()
