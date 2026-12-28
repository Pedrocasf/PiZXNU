// The Pi's screen in the window of tools/piload.ps1 -Touch.
// xnu/pexpert/pexpert/arm/console_screen.h says how it comes; tools/pi_screen.py
// is the same in Python. For the compiler of Windows PowerShell 5.1: C# 5.
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
using System.IO.Compression;
using System.Runtime.InteropServices;
using System.Windows.Forms;

public class PiScreen : Control {
    const int W = 320, H = 480, Tile = 16, Columns = W / Tile, Tiles = W * H / Tile / Tile;
    const int TileBytes = Tile * Tile * 2, FrameMin = 14, NetMax = 1514, ScreenMax = 17000;
    static readonly uint[] table = MakeTable();

    readonly Bitmap picture = new Bitmap(W, H, PixelFormat.Format16bppRgb565);
    readonly Bitmap shown = new Bitmap(W, H, PixelFormat.Format16bppRgb565);
    Bitmap turned = new Bitmap(1, 1);
    byte[] buf = new byte[65536];
    int have;
    DateTime since;
    public int Pictures;        // 0: this kernel sends none
    public int Turn;            // quarters clockwise with which to show it
    public bool NeedAll = true; // ask the Pi for all of it

    public PiScreen() {
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint |
                 ControlStyles.OptimizedDoubleBuffer | ControlStyles.Opaque, true);
    }

    static uint[] MakeTable() {
        uint[] t = new uint[256];
        for (uint i = 0; i < 256; i++) {
            uint c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) != 0 ? 0xEDB88320 ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }

    static int Checksum(byte[] data, int at, int length) {
        uint c = 0xFFFFFFFF;
        for (int i = at; i < at + length; i++) c = table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
        return (int)(~c & 0xFFFF);
    }

    // Takes what the serial port gave; returns it without the picture's parts.
    public byte[] Filter(byte[] data, int length) {
        MemoryStream rest = new MemoryStream();
        if (have > 0 && (DateTime.UtcNow - since).TotalSeconds > 1) {
            rest.Write(buf, 0, have);           // not a part after all
            have = 0;
        }
        since = DateTime.UtcNow;
        if (have + length > buf.Length) Array.Resize(ref buf, (have + length) * 2);
        Buffer.BlockCopy(data, 0, buf, have, length);
        have += length;
        int at = 0;
        while (at < have) {
            int next = Array.IndexOf(buf, (byte)0x10, at, have - at);
            if (next < 0) next = have;
            rest.Write(buf, at, next - at);
            at = next;
            if (have - at < 2) break;
            byte kind = buf[at + 1];
            int size = 0;
            if (kind == 'n' || kind == 's') {
                if (have - at < 4) break;
                size = buf[at + 2] | buf[at + 3] << 8;
            }
            if (size < FrameMin || size > (kind == 's' ? ScreenMax : NetMax)) {
                rest.WriteByte(buf[at++]);
                continue;
            }
            if (have - at < size + 6) break;
            bool good = Checksum(buf, at + 4, size) == (buf[at + 4 + size] | buf[at + 5 + size] << 8);
            if (kind == 's') {
                if (!good || !Take(at + 4, size)) NeedAll = true;
                at += good ? size + 6 : 1;
            } else {
                // The network's; whoever gets it checks it too.
                int pass = good ? size + 6 : 1;
                rest.Write(buf, at, pass);
                at += pass;
            }
        }
        have -= at;
        Buffer.BlockCopy(buf, at, buf, 0, have);
        return rest.ToArray();
    }

    bool Take(int at, int size) {
        int count = buf[at] | (buf[at + 1] & 0x0F) << 8;
        bool more = (buf[at + 1] & 0x80) != 0;  // of the same picture: do not show it yet
        if (count == 0 || count > Tiles || 2 + 2 * count > size) return false;
        byte[] pixels = new byte[count * TileBytes];
        try {
            using (DeflateStream s = new DeflateStream(
                new MemoryStream(buf, at + 2 + 2 * count, size - 2 - 2 * count), CompressionMode.Decompress)) {
                int got = 0, n;
                while (got < pixels.Length && (n = s.Read(pixels, got, pixels.Length - got)) > 0) got += n;
                if (got < pixels.Length) return false;
            }
        } catch (InvalidDataException) { return false; }
        for (int i = 0; i < count; i++)
            if ((buf[at + 2 + 2 * i] | buf[at + 3 + 2 * i] << 8) >= Tiles) return false;
        BitmapData bits = picture.LockBits(new Rectangle(0, 0, W, H), ImageLockMode.ReadWrite, picture.PixelFormat);
        for (int i = 0; i < count; i++) {
            int tile = buf[at + 2 + 2 * i] | buf[at + 3 + 2 * i] << 8;
            for (int y = 0; y < Tile; y++)
                Marshal.Copy(pixels, i * TileBytes + y * Tile * 2, new IntPtr(bits.Scan0.ToInt64() +
                    (tile / Columns * Tile + y) * bits.Stride + tile % Columns * Tile * 2), Tile * 2);
        }
        picture.UnlockBits(bits);
        if (more) return true;
        Pictures++;
        Turn = buf[at + 1] >> 4 & 3;
        using (Graphics g = Graphics.FromImage(shown)) {
            g.CompositingMode = CompositingMode.SourceCopy;
            g.DrawImageUnscaled(picture, 0, 0);
        }
        turned.Dispose();
        turned = (Bitmap)shown.Clone();
        turned.RotateFlip(Turn == 1 ? RotateFlipType.Rotate90FlipNone : Turn == 2 ? RotateFlipType.Rotate180FlipNone :
            Turn == 3 ? RotateFlipType.Rotate270FlipNone : RotateFlipType.RotateNoneFlipNone);
        Invalidate();
        return true;
    }

    public void Save(string path) { shown.Save(path, ImageFormat.Png); }

    protected override void OnPaint(PaintEventArgs e) {
        if (Pictures == 0) { e.Graphics.Clear(BackColor); return; }
        e.Graphics.CompositingMode = CompositingMode.SourceCopy;
        e.Graphics.InterpolationMode = InterpolationMode.HighQualityBilinear;
        e.Graphics.PixelOffsetMode = PixelOffsetMode.Half;
        using (ImageAttributes edge = new ImageAttributes()) {
            edge.SetWrapMode(WrapMode.TileFlipXY);
            e.Graphics.DrawImage(turned, ClientRectangle, 0, 0, turned.Width, turned.Height, GraphicsUnit.Pixel, edge);
        }
    }
}
