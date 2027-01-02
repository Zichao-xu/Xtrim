// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
// The Windows app and the service have independent lifetimes. Update the
// on-disk image without killing either process or writing through an open file.
using System;
using System.Collections.Generic;
using System.IO;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Security.Cryptography;

static class InstallFiles {
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    static extern bool MoveFileEx(string from, string to, int flags);
    const int DelayUntilReboot = 4;

    static string Digest(string path) {
        using (var f = new FileStream(path, FileMode.Open, FileAccess.Read,
                                       FileShare.ReadWrite | FileShare.Delete))
        using (var hash = SHA256.Create())
            return Convert.ToBase64String(hash.ComputeHash(f));
    }

    static void EnsureDirectory(string dir) {
        Directory.CreateDirectory(dir);
        if ((File.GetAttributes(dir) & FileAttributes.ReparsePoint) != 0)
            throw new UnauthorizedAccessException();
    }

    sealed class Change {
        public string Target, Pending, Previous;
        public bool Moved, Placed;
    }

    // The GUI and the service share the basename xtrim.exe. Never stop a
    // different installation, another user's app or the service under bin.
    static void CloseDesktop(string dir) {
        string gui = Path.GetFullPath(Path.Combine(dir,"Xtrim.exe"));
        int session = Process.GetCurrentProcess().SessionId;
        foreach (var process in Process.GetProcessesByName("Xtrim")) {
            using (process) {
                try {
                    if (process.SessionId != session ||
                        !String.Equals(process.MainModule.FileName,gui,StringComparison.OrdinalIgnoreCase)) continue;
                    // The existing app hides on WM_CLOSE. Even a hidden or
                    // unresponsive instance must release the old WebView.
                    if (process.CloseMainWindow() && process.WaitForExit(1000)) continue;
                    process.Kill();
                    if (!process.WaitForExit(5000)) throw new IOException("Desktop still running",32);
                } catch (InvalidOperationException) { /* Already exited. */ }
                  catch (System.ComponentModel.Win32Exception) { /* Not ours to control. */ }
            }
        }
    }

    static int Main(string[] args) {
        if (args.Length==2 && args[0]=="--close") {
            CloseDesktop(args[1]);
            return 0;
        }
        if (args.Length != 1) return 1;
        string source = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "payload");
        var changes = new List<Change>();
        string name = "Xtrim";
        try {
            EnsureDirectory(args[0]);
            foreach (string file in Directory.GetFiles(source, "*", SearchOption.AllDirectories)) {
                name = file.Substring(source.Length + 1);
                string path = Path.Combine(args[0], name);
                string dir = args[0];
                foreach (string part in (Path.GetDirectoryName(name) ?? "").Split('\\')) {
                    dir = Path.Combine(dir, part);
                    EnsureDirectory(dir);
                }
                bool exists = File.Exists(path);
                if (exists) {
                    if ((File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0)
                        throw new UnauthorizedAccessException();
                    if (new FileInfo(path).Length == new FileInfo(file).Length && Digest(path) == Digest(file))
                        continue;
                }
                // Stage beside the destination to inherit Program Files permissions.
                string tmp = path + "." + Guid.NewGuid().ToString("N");
                var change = new Change { Target=path, Pending=tmp, Previous=exists ? tmp+".old" : null };
                changes.Add(change);
                File.Copy(file,tmp);
            }
            name = "Xtrim.exe";
            CloseDesktop(args[0]);
            foreach (var c in changes) {
                name = Path.GetFileName(c.Target);
                if (c.Previous != null) {
                    File.Move(c.Target,c.Previous);
                    c.Moved = true;
                }
                File.Move(c.Pending,c.Target);
                c.Placed = true;
            }
        } catch (Exception ex) {
            bool rollback = true;
            changes.Reverse();
            foreach (var c in changes) {
                try {
                    if (c.Placed) File.Delete(c.Target);
                    if (c.Moved) File.Move(c.Previous,c.Target);
                    File.Delete(c.Pending);
                } catch (IOException) { rollback=false; }
                  catch (UnauthorizedAccessException) { rollback=false; }
            }
            Console.Write(Path.GetFileName(name));
            int code = ex.HResult & 65535;
            if (!rollback) return 4;
            if (code==32 || code==33) return 3;
            return code==5 ? 5 : 1;
        }
        // Only ever schedule removal of a uniquely renamed OLD file. The live
        // path must survive reinstalling again before reboot.
        bool restart = false;
        foreach (var c in changes) {
            if (!c.Moved) continue;
            try {
                File.SetAttributes(c.Previous,FileAttributes.Normal);
                File.Delete(c.Previous);
            } catch (IOException) { restart=true; }
              catch (UnauthorizedAccessException) { restart=true; }
            if (File.Exists(c.Previous)) MoveFileEx(c.Previous,null,DelayUntilReboot);
        }
        return restart ? 3010 : 0;
    }
}
