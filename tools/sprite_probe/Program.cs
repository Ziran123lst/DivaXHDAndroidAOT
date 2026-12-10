// sprite_probe.cs — DIVA X SpriteSet 解析工具（解析层，不触碰 Native，Linux 可跑）。
// 子命令:
//   list <file.spr> [filter]            列出 sprite 名/贴图索引/UV 矩形
//   tex  <file.spr> <texIndex> <out.raw> 导出指定贴图的原始像素字节（未压缩格式）
//   dump <file.spr> <out.txt>            导出全部贴图清单与 sprite 清单
using System;
using System.IO;
using MikuMikuLibrary.Sprites;

class Program
{
    static int Main(string[] args)
    {
        if (args.Length < 2) { Console.Error.WriteLine(Usage()); return 2; }
        var cmd = args[0];
        var sprPath = args[1];
        var set = new SpriteSet();
        set.Load(sprPath);

        if (cmd == "list")
        {
            var filter = args.Length > 2 ? args[2] : null;
            Console.WriteLine($"sprite 数: {set.Sprites.Count}");
            Console.WriteLine($"贴图数: {set.TextureSet.Textures.Count}");
            for (int i = 0; i < set.Sprites.Count; i++)
            {
                var s = set.Sprites[i];
                var name = s.Name ?? "(null)";
                if (filter != null && name.IndexOf(filter, StringComparison.OrdinalIgnoreCase) < 0) continue;
                Console.WriteLine($"  SPR[{i}] {name}  tex={s.TextureIndex}  uv=({s.RectangleBegin.X:F4},{s.RectangleBegin.Y:F4})-({s.RectangleEnd.X:F4},{s.RectangleEnd.Y:F4})  pos=({s.X:F1},{s.Y:F1}) size=({s.Width:F1}x{s.Height:F1})");
            }
            return 0;
        }
        if (cmd == "tex")
        {
            if (args.Length < 4) { Console.Error.WriteLine(Usage()); return 2; }
            int idx = int.Parse(args[2]);
            var tex = set.TextureSet.Textures[idx];
            var st = tex[0];
            Console.WriteLine($"TEX[{idx}] {tex.Name} {st.Width}x{st.Height} {st.Format} data={st.Data.Length}");
            File.WriteAllBytes(args[3], st.Data);
            Console.WriteLine($"written {args[3]} ({st.Width}x{st.Height} {st.Format})");
            return 0;
        }
        if (cmd == "meta")
        {
            for (int i = 0; i < set.TextureSet.Textures.Count; i++)
            {
                var t = set.TextureSet.Textures[i];
                Console.WriteLine($"TEX\t{i}\t{t.Name}\t{t.Width}\t{t.Height}\t{t.Format}\t{t.MipMapCount}\t{t.ArraySize}");
            }
            for (int i = 0; i < set.Sprites.Count; i++)
            {
                var s = set.Sprites[i];
                Console.WriteLine($"SPR\t{i}\t{s.Name}\t{s.TextureIndex}\t{s.RectangleBegin.X:F6}\t{s.RectangleBegin.Y:F6}\t{s.RectangleEnd.X:F6}\t{s.RectangleEnd.Y:F6}\t{s.X:F1}\t{s.Y:F1}\t{s.Width:F1}\t{s.Height:F1}");
            }
            return 0;
        }
        Console.Error.WriteLine(Usage());
        return 2;
    }
    static string Usage() => "usage: sprite_probe {list|tex|meta} <file.spr> [args...]";
}
