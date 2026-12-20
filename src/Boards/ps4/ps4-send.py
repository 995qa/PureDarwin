#!/usr/bin/env python3
# Copyright (c) 2026 The PureDarwin Project, SPDX-License-Identifier: MPL-2.0 OR BSD-2-Clause
#
# Upload the PS4 loader's kernel and root image to /data over GoldHEN's FTP
# server, then start the loader ELF with the GoldHEN PayLoader server.
#
# Default transport is HTTP POST of the raw ELF to http://PS4:9090/ (GoldHEN
# 2.4b PayLoader).  --raw streams the ELF over TCP instead, for an old
# BinLoader on 9090 or an ELF loader such as elfldr on 9021.

import argparse
import ftplib
import http.client
import io
import os
import socket
import sys
import time

KERNEL_NAME = "puredarwin-ps4-kernel"
ROOT_NAME = "puredarwin-ps4-root.img"
LOADER_NAME = "ps4_loader.elf"
# presence of this file in /data makes the loader boot the root image from a
# USB disk (persistent, read-write) instead of copying it into RAM
USB_ROOT_MARKER = "puredarwin-ps4-usb-root"

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))


def remote_size(ftp, name):
    try:
        return ftp.size(name)
    except Exception:
        return None


def upload_ftp(host, port, files):
    print("uploading %d files to %s:%d/data" % (len(files), host, port))
    last_error = None
    for attempt in range(3):
        ftp = ftplib.FTP()
        try:
            ftp.connect(host, port, timeout=120)
            ftp.login()
            ftp.cwd("/data")
            for local, remote in files:
                size = os.path.getsize(local)
                have = remote_size(ftp, remote)
                if have is not None and have != size:
                    print("  /data/%s has %d bytes, replacing with %d" %
                          (remote, have, size))
                print("  %s -> /data/%s (%d bytes, %.1f MiB)" %
                      (local, remote, size, size / 1048576.0))
                sent = [0]

                def progress(block):
                    sent[0] += len(block)

                with open(local, "rb") as f:
                    ftp.storbinary("STOR " + remote, f, blocksize=65536,
                                   callback=progress)
                if sent[0] != size:
                    raise RuntimeError("%s: sent %d of %d bytes" %
                                       (remote, sent[0], size))
                have = remote_size(ftp, remote)
                if have is None:
                    print("  warning: server did not report SIZE for %s" % remote)
                elif have != size:
                    raise RuntimeError("%s: server stored %d of %d bytes" %
                                       (remote, have, size))
            try:
                ftp.quit()
            except Exception:
                ftp.close()
            return
        except Exception as e:
            last_error = e
            try:
                ftp.close()
            except Exception:
                pass
            if attempt < 2:
                print("upload failed (attempt %d): %s; retrying" % (attempt + 1, e))
                time.sleep(2)
    raise last_error


def set_usb_marker(host, port, enable):
    last_error = None
    for attempt in range(3):
        ftp = ftplib.FTP()
        try:
            ftp.connect(host, port, timeout=60)
            ftp.login()
            ftp.cwd("/data")
            if enable:
                ftp.storbinary("STOR " + USB_ROOT_MARKER, io.BytesIO(b""))
                print("  created /data/%s (USB persistent root mode)" %
                      USB_ROOT_MARKER)
            else:
                try:
                    ftp.delete(USB_ROOT_MARKER)
                    print("  removed /data/%s (RAM root mode)" %
                          USB_ROOT_MARKER)
                except ftplib.error_perm:
                    pass
            try:
                ftp.quit()
            except Exception:
                ftp.close()
            return
        except Exception as e:
            last_error = e
            try:
                ftp.close()
            except Exception:
                pass
            if attempt < 2:
                print("marker update failed (attempt %d): %s; retrying" %
                      (attempt + 1, e))
                time.sleep(2)
    raise last_error


def send_http(host, port, loader_path):
    with open(loader_path, "rb") as f:
        payload = f.read()
    print("sending %s to PayLoader http://%s:%d/ (%d bytes)" %
          (loader_path, host, port, len(payload)))
    conn = http.client.HTTPConnection(host, port, timeout=60)
    try:
        conn.request("POST", "/", body=payload,
                     headers={"Content-Type": "application/octet-stream"})
        resp = conn.getresponse()
        body = resp.read(512)
    finally:
        conn.close()
    if resp.status not in (200, 202, 204):
        raise RuntimeError("PayLoader returned HTTP %d: %r" %
                           (resp.status, body[:200]))


def send_raw(host, port, loader_path):
    with open(loader_path, "rb") as f:
        payload = f.read()
    print("sending %s to raw TCP %s:%d (%d bytes)" %
          (loader_path, host, port, len(payload)))
    sock = socket.create_connection((host, port), timeout=30)
    try:
        sock.sendall(payload)
        try:
            sock.shutdown(socket.SHUT_WR)
        except OSError:
            pass
        sock.settimeout(2)
        try:
            sock.recv(256)
        except OSError:
            pass
    finally:
        sock.close()


def main():
    parser = argparse.ArgumentParser(
        description="Send a PureDarwin PS4 image to a GoldHEN console")
    parser.add_argument("host", help="PS4 IP address or host name")
    parser.add_argument("--loader", default=os.path.join(SCRIPT_DIR, LOADER_NAME),
                        help="loader ELF (default: %(default)s)")
    parser.add_argument("--kernel", default=os.path.join(SCRIPT_DIR, KERNEL_NAME),
                        help="boot kernel collection (default: %(default)s)")
    parser.add_argument("--root", default=os.path.join(SCRIPT_DIR, ROOT_NAME),
                        help="root disk image (default: %(default)s)")
    parser.add_argument("--ftp-port", type=int, default=2121,
                        help="GoldHEN FTP port (default: %(default)s)")
    parser.add_argument("--payload-port", type=int, default=9090,
                        help="PayLoader/binloader port (default: %(default)s)")
    parser.add_argument("--raw", action="store_true",
                        help="stream the ELF over raw TCP instead of HTTP POST")
    parser.add_argument("--skip-upload", action="store_true",
                        help="do not upload the kernel and root image again")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--usb-root", action="store_true",
                      help="boot a USB disk holding the root image (persistent); "
                           "does not upload the root image")
    mode.add_argument("--ram-root", action="store_true",
                      help="boot the root image copied into RAM (default)")
    args = parser.parse_args()
    usb_root = args.usb_root

    check = [args.loader]
    if not args.skip_upload:
        check.append(args.kernel)
        if not usb_root:
            check.append(args.root)
    for path in check:
        if not os.path.isfile(path):
            parser.error("missing file: %s" % path)

    try:
        if not args.skip_upload:
            files = [(args.kernel, KERNEL_NAME)]
            if not usb_root:
                files.append((args.root, ROOT_NAME))
            upload_ftp(args.host, args.ftp_port, files)
        set_usb_marker(args.host, args.ftp_port, usb_root)
        if args.raw:
            send_raw(args.host, args.payload_port, args.loader)
        else:
            send_http(args.host, args.payload_port, args.loader)
    except Exception as e:
        print("error: %s" % e, file=sys.stderr)
        return 1
    print("sent; the loader logs 'ps4-loader: start' on the PS4 UART and klog")
    return 0


if __name__ == "__main__":
    sys.exit(main())
