using System.Drawing.Imaging;
using System.Runtime.InteropServices;

namespace WoWViewer
{
    public static class CLSRenderer
    {
        // ── Tile-type colour table ─────────────────────────────────────────────
        private static readonly int[] TileArgb = BuildTileArgb();

        // The tile colour for a tile ID, for the 3D view's flat shading. The same table the 2D view
        // uses, so the ground reads the same way in both views.
        public static int TileColour(int tileId) => TileArgb[tileId & 0xFF];

        // The engine's own reading of the ATM byte: type = byte & 15, slope = (byte >> 4) + 1, and
        // IsWater(type) is type 1, 2 or 3. The old table indexed by the whole byte, so land bytes
        // 4 to 16 (flat ground with slope 1) were coloured blue as if they were water, which is the
        // light blue on the flat areas and mountains.
        private static int[] BuildTileArgb()
        {
            var c = new int[256];
            for (int b = 0; b < 256; b++)
            {
                int type = b & 15;          // the low nibble is the terrain type
                int slope = (b >> 4) + 1;   // the high nibble plus one is the slope, 1 is flat

                int argb;
                if (type == 0) argb = unchecked((int)0xFF000000); // unused
                else if (type >= 1 && type <= 3) // water, three shades by type
                {
                    if (type == 1) argb = unchecked((int)0xFF1A2A4A); // deep water
                    else if (type == 2) argb = unchecked((int)0xFF2A4A6A); // medium water
                    else argb = unchecked((int)0xFF3A5A7A); // shallow water
                }
                else // land, shaded by slope: flat is a little darker than steep
                {
                    float bright = 0.75f + Math.Min(slope, 8) * 0.03f; // slope 1 is 0.78, slope 8 is 0.99
                    int r, g, b2;
                    if (type >= 4 && type <= 8) { r = 0x7A; g = 0x6A; b2 = 0x5A; } // road, grey
                    else if (type == 9) { r = 0x5A; g = 0x4A; b2 = 0x3A; } // dirt, dark brown
                    else if (type == 10) { r = 0x6A; g = 0x5A; b2 = 0x4A; } // rock, grey
                    else if (type == 11) { r = 0x8A; g = 0x7A; b2 = 0x6A; } // sand, light brown
                    else if (type == 12) { r = 0x4A; g = 0x7A; b2 = 0x3A; } // grass, green
                    else if (type == 13) { r = 0x5A; g = 0x8A; b2 = 0x4A; } // grass variant, lighter green
                    else if (type == 14) { r = 0x9A; g = 0x8A; b2 = 0x7A; } // stone, light grey
                    else { r = 0xAA; g = 0x9A; b2 = 0x8A; } // any other land type, grey
                    r = Math.Min(255, (int)(r * bright));
                    g = Math.Min(255, (int)(g * bright));
                    b2 = Math.Min(255, (int)(b2 * bright));
                    argb = unchecked((int)(0xFF000000u | ((uint)r << 16) | ((uint)g << 8) | (uint)b2));
                }
                c[b] = argb;
            }
            return c;
        }

        // ── Shared pixel-write helper (no unsafe needed) ──────────────────────
        private static Bitmap WriteBitmap(int w, int h, int[] pixels)
        {
            var bmp = new Bitmap(w, h, PixelFormat.Format32bppArgb);
            var bd = bmp.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.WriteOnly, PixelFormat.Format32bppArgb);
            Marshal.Copy(pixels, 0, bd.Scan0, pixels.Length);
            bmp.UnlockBits(bd);
            return bmp;
        }

        // ── Tile map ──────────────────────────────────────────────────────────
        public static Bitmap RenderTileMap(CLSModel model)
        {
            if (model.Tiles == null || model.TileW == 0) return new Bitmap(1, 1);
            int w = model.GridW, h = model.GridH, n = w * h;
            var px = new int[n];
            for (int i = 0; i < n; i++)
            {
                int row = Math.Min(i / w, model.TileH - 1);
                int col = Math.Min(i % w, model.TileW - 1);
                px[i] = TileArgb[model.Tiles[row * model.TileW + col]];
            }
            return WriteBitmap(w, h, px);
        }

        // ── Heightmap ─────────────────────────────────────────────────────────
        public static Bitmap RenderHeightmap(CLSModel model)
        {
            if (model.Heights.Length == 0) return new Bitmap(1, 1);
            int w = model.GridW, h = model.GridH, n = w * h;
            byte maxH = model.Heights.Max();
            if (maxH == 0) maxH = 1;
            var px = new int[n];
            for (int i = 0; i < n; i++)
            {
                byte raw = model.Heights[i];
                if (raw == 0) { px[i] = unchecked((int)0xFF1A2A3A); continue; }
                byte level = (byte)(60 + raw * 195 / maxH);
                px[i] = unchecked((int)(0xFF000000u | ((uint)level << 16) | ((uint)level << 8) | level));
            }
            return WriteBitmap(w, h, px);
        }

        // ── Composite (tile colour × height brightness) ───────────────────────
        public static Bitmap RenderComposite(CLSModel model)
        {
            if (model.Heights.Length == 0) return RenderTileMap(model);
            int w = model.GridW, h = model.GridH, n = w * h;
            byte maxH = model.Heights.Max();
            if (maxH == 0) maxH = 1;
            var px = new int[n];
            for (int i = 0; i < n; i++)
            {
                int row = i / w, col = i % w;
                byte hgt = model.Heights[i];

                int baseArgb = TileArgb[1]; // default water
                if (model.Tiles != null && row < model.TileH && col < model.TileW)
                    baseArgb = TileArgb[model.Tiles[row * model.TileW + col]];

                // The tile colour already carries its slope shading, so the height only adds a little
                // relief: flat areas stay flat and do not get lighter just from being high.
                float bright = hgt == 0 ? 0.55f : 0.85f + hgt / (float)maxH * 0.15f;
                int r = Math.Min(255, (int)(((baseArgb >> 16) & 0xFF) * bright));
                int g = Math.Min(255, (int)(((baseArgb >> 8) & 0xFF) * bright));
                int b = Math.Min(255, (int)(((baseArgb) & 0xFF) * bright));
                px[i] = unchecked((int)(0xFF000000u | ((uint)r << 16) | ((uint)g << 8) | (uint)b));
            }
            return WriteBitmap(w, h, px);
        }
    }
}