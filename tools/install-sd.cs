// What tools/install-sd.ps1 does to a card, or to a file with a card's image.
using System;
using System.ComponentModel;
using System.IO;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

public static class PiCard {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern SafeFileHandle CreateFile(string name, uint access, uint share,
        IntPtr security, uint disposition, uint flags, IntPtr template);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool DeviceIoControl(SafeFileHandle h, uint code, IntPtr a, int an,
        IntPtr b, int bn, out int got, IntPtr overlapped);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool DefineDosDevice(uint flags, string letter, string target);
    const uint LockVolume = 0x90018, DismountVolume = 0x90020;
    const int MB = 1 << 20, Sector = 512, Block = 4096, BlockBits = Block * 8;

    // .NET opens no disks by name.
    static SafeFileHandle Handle(string name) {
        return CreateFile(name, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero);
    }
    static FileStream Open(string name) {
        SafeFileHandle h = Handle(name);
        if (h.IsInvalid) throw new Win32Exception(Marshal.GetLastWin32Error());
        return new FileStream(h, FileAccess.ReadWrite, Block);
    }
    static void Fill(Stream s, byte[] b) {
        for (int n = 0, got; n < b.Length; n += got)
            if ((got = s.Read(b, n, b.Length - n)) <= 0) throw new IOException("it ended too early");
    }
    static byte[] Get(Stream s, long at, int length) {
        byte[] b = new byte[length];
        s.Position = at;
        Fill(s, b);
        return b;
    }
    // Writes, and reads it back from the card.
    static void Put(FileStream s, long at, byte[] b) {
        s.Position = at;
        s.Write(b, 0, b.Length);
        s.Flush(true);
        if (!Same(Get(s, at, b.Length), b)) throw new IOException("the card reads back differently at byte " + at);
    }
    static bool Same(byte[] a, byte[] b) {
        for (int i = 0; i < a.Length; i++) if (a[i] != b[i]) return false;
        return true;
    }
    static void Show(string what, long n, long all) {
        Console.Write("\r{0} {1}%  ", what, n * 100 / all);
    }

    // The first MB has the partition table. It goes last, so that a card that
    // was left half written doesn't look like a good one.
    public static void Write(string image, string device) {
        byte[] a = new byte[MB], b = new byte[MB];
        using (FileStream from = File.OpenRead(image)) using (FileStream to = Open(device)) {
            long all = from.Length / MB;
            if (all == 0 || from.Length % MB != 0) throw new IOException("the image's size is odd");
            for (long n = 1; n <= all; n++) {
                from.Position = to.Position = n % all * MB;
                Fill(from, a);
                to.Write(a, 0, MB);
                if (n % 8 == 0 || n == all) Show("Writing", n, all);
            }
            to.Flush(true);
            Console.WriteLine();
            from.Position = to.Position = 0;
            for (long n = 1; n <= all; n++) {
                Fill(from, a);
                Fill(to, b);
                if (!Same(a, b)) throw new IOException("the card reads back differently in MB " + (n - 1));
                if (n % 8 == 0 || n == all) Show("Checking", n, all);
            }
            Console.WriteLine();
        }
    }

    // A drive letter only for this user and until Unlend, for a volume without
    // one. volume is its path as Get-Volume has it: \\?\Volume{...}\
    static string Target(string volume) { return @"\??\" + volume.Substring(4).TrimEnd('\\'); }
    public static string Lend(string volume) {
        for (char c = 'Z'; c > 'F'; c--) {
            if (Array.IndexOf(Environment.GetLogicalDrives(), c + @":\") >= 0) continue;
            if (!DefineDosDevice(1, c + ":", Target(volume))) throw new Win32Exception(Marshal.GetLastWin32Error());
            return c.ToString();
        }
        throw new IOException("no drive letter is free");
    }
    public static void Unlend(string letter, string volume) {
        DefineDosDevice(1 | 2 | 4, letter + ":", Target(volume));       // only if it is that one
    }

    static uint Little(byte[] b, int at) { return BitConverter.ToUInt32(b, at); }
    static uint Big(byte[] b, int at) {
        return (uint)(b[at] << 24 | b[at + 1] << 16 | b[at + 2] << 8 | b[at + 3]);
    }
    static void SetBig(byte[] b, int at, uint v) {
        for (int i = 0; i < 4; i++) b[at + i] = (byte)(v >> (24 - 8 * i));
    }
    static void Mark(byte[] map, long block, bool used) {
        byte bit = (byte)(0x80 >> (int)(block % 8));
        if (used) map[block / 8] |= bit; else map[block / 8] &= (byte)~bit;
    }

    // Makes iOS's data partition, the last one, fill the card. All that is in
    // it stays where it is; HFS+ only has to learn of the new blocks: from its
    // header, the copy of that at the end, and the map of blocks in use, which
    // grows into the new space. backup, if any, gets a copy of the partition
    // first. disk: the number of Windows's disk, or -1 for a file.
    public static string Grow(string device, long size, int disk, string backup) {
        using (FileStream s = Open(device)) {
            byte[] first = Get(s, 0, Block);
            if (first[510] != 0x55 || first[511] != 0xAA) throw new IOException("the card has no partition table");
            int entry = -1, volumes = 0;
            long start = 0;
            for (int i = 0; i < 4; i++) {
                int e = 446 + 16 * i;
                if (first[e + 4] == 0) continue;
                if (Little(first, e + 8) > start) { start = Little(first, e + 8); entry = i; }
                if (first[e + 4] == 0xAF) volumes++;
            }
            if (volumes != 2 || first[446 + 16 * entry + 4] != 0xAF || start % 8 != 0)
                throw new IOException("the card's partitions are not those of tools/install-sd");
            int at = 446 + 16 * entry;
            long begin = start * Sector;

            byte[] head = Get(s, begin, Block);
            const int H = 1024;         // the header in its block
            long total = Big(head, H + 44), free = Big(head, H + 48);
            if (head[H] != 'H' || head[H + 1] != '+' || Big(head, H + 40) != Block ||
                (Big(head, H + 4) & 0x2000) != 0 || total * 8 > Little(first, at + 12))
                throw new IOException("the data partition is not as tools/install-sd makes it");
            long all = Math.Min((size / Sector - start) / 8, (uint.MaxValue - start) / 8);
            if (all < total + 256) return "The data partition fills the card already.";

            // The map: where it is, and all of it with the new blocks.
            const int A = H + 112;
            int had = (int)Big(head, A + 12), need = (int)((all + BlockBits - 1) / BlockBits);
            int slot = 0;
            byte[] map = new byte[(long)need * Block];
            long[] place = new long[need];
            int known = 0;
            for (; slot < 8 && Big(head, A + 20 + 8 * slot) != 0; slot++)
                for (uint n = 0; n < Big(head, A + 20 + 8 * slot); n++, known++) {
                    if (known >= need) throw new IOException("the data partition's map is too long");
                    place[known] = Big(head, A + 16 + 8 * slot) + n;
                    Get(s, begin + place[known] * Block, Block).CopyTo(map, (long)known * Block);
                }
            if (known != had || (long)had * BlockBits < total) throw new IOException("the data partition's map is damaged");
            int more = need - had;
            if (more > 0 && slot == 8) throw new IOException("the data partition's map is in too many pieces");
            byte[] before = (byte[])map.Clone();
            for (long n = total; n < (long)need * BlockBits; n++) Mark(map, n, false);
            Mark(map, total - 1, false);        // the old copy of the header
            Mark(map, all - 1, true);
            for (int n = 0; n < more; n++) {
                place[had + n] = total + n;
                Mark(map, total + n, true);
            }

            if (!string.IsNullOrEmpty(backup))
                using (FileStream to = new FileStream(backup, FileMode.CreateNew)) {
                    to.Write(first, 0, Block);
                    s.Position = begin;
                    byte[] b = new byte[Block * 16];
                    for (long n = 0; n < total; n += 16) {
                        if (total - n < 16) b = new byte[(total - n) * Block];
                        Fill(s, b);
                        to.Write(b, 0, b.Length);
                        if (n % 4096 == 0) Show("Saving a copy", n, total);
                    }
                    to.Flush(true);
                    Console.WriteLine("\rSaved a copy to " + backup);
                }

            if (more > 0) {
                SetBig(head, A + 4, (uint)(need * Block));
                SetBig(head, A + 12, (uint)need);
                SetBig(head, A + 16 + 8 * slot, (uint)total);
                SetBig(head, A + 20 + 8 * slot, (uint)more);
            }
            SetBig(head, H + 44, (uint)all);
            SetBig(head, H + 48, (uint)(free + all - total - more));

            // Windows must not have the volume open while its blocks change.
            using (SafeFileHandle v = disk < 0 ? null : Handle(@"\\?\GLOBALROOT\Device\Harddisk" + disk + @"\Partition" + (entry + 1))) {
                int got;
                if (v != null && !v.IsInvalid) {
                    DeviceIoControl(v, LockVolume, IntPtr.Zero, 0, IntPtr.Zero, 0, out got, IntPtr.Zero);
                    DeviceIoControl(v, DismountVolume, IntPtr.Zero, 0, IntPtr.Zero, 0, out got, IntPtr.Zero);
                }
                // In this order the volume is good, at the old size or the new
                // one, wherever it stops: new space, partition table, header.
                byte[] end = new byte[Block], part = new byte[Block];
                Array.Copy(head, H, end, Block - H, Sector);
                Put(s, begin + (all - 1) * Block, end);
                for (int pass = 0; pass < 2; pass++)
                    for (int n = need - 1; n >= 0; n--) {
                        if (n >= had != (pass == 0)) continue;
                        bool changed = n >= had;
                        for (int i = 0; i < Block && !changed; i++)
                            changed = map[(long)n * Block + i] != before[(long)n * Block + i];
                        Array.Copy(map, (long)n * Block, part, 0, Block);
                        if (changed) Put(s, begin + place[n] * Block, part);
                    }
                BitConverter.GetBytes((uint)(all * 8)).CopyTo(first, at + 12);
                Put(s, 0, first);
                Put(s, begin, head);
            }
            return string.Format("Room for apps and data: {0} MB, {1} MB of it free (before: {2} MB)",
                all / 256, Big(head, H + 48) / 256, total / 256);
        }
    }
}
