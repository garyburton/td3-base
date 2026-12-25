#!/usr/bin/env python3
import sys, subprocess, tempfile, os
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(root, 'tools'))
import td3fw
syx = open(os.path.join(root, 'build', 'td3-firmware.syx'), 'rb').read()
img, info = td3fw.decode(syx)
binimg = open(os.path.join(root, 'build', 'td3-firmware.bin'), 'rb').read()
if img != binimg:
    print('DIFF syx: decoded image mismatch'); sys.exit(1)
print('MATCH syx')
