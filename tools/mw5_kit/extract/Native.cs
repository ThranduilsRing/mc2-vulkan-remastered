using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Runtime.Intrinsics;
using System.Text;
using Newtonsoft.Json;

namespace Mw5Extract;

// All transforms are local UE coordinates, centimeters, quaternion XYZW.
public record Bone(string name, int parent, float[] translation, float[] rotation, float[] scale);
public record Influence(uint bone, float weight);
public record Vertex(float[] position, float[] normal, float[] uv, Influence[] influences);
public record Channel(float[] times, float[][] values);
public record Track(int bone, Channel translation, Channel rotation, Channel scale);
public record Clip(int frames, float fps, Track[] tracks);

public static class Native
{
    // Maps each mesh bone to its index in the (possibly larger) clip skeleton by name; parents must agree.
    // A bone named in `optional` may be missing from the clip skeleton (index -1: no track, it stays at rest), but only a leaf.
    public static int[] BindBones((string name, int parent)[] mesh, (string name, int parent)[] skeleton, string[]? optional = null)
    {
        var index = new Dictionary<string, int>(StringComparer.Ordinal);
        for (int i = 0; i < skeleton.Length; i++) index[skeleton[i].name] = i;
        var map = new int[mesh.Length];
        for (int i = 0; i < mesh.Length; i++)
        {
            if (!index.TryGetValue(mesh[i].name, out map[i]))
            {
                if (optional == null || !optional.Contains(mesh[i].name, StringComparer.OrdinalIgnoreCase) || mesh.Any(b => b.parent == i))
                    throw new InvalidDataException($"Mesh bone {mesh[i].name} missing from clip skeleton");
                map[i] = -1;
                continue;
            }
            string? want = mesh[i].parent < 0 ? null : mesh[mesh[i].parent].name;
            int p = skeleton[map[i]].parent;
            if (want != (p < 0 ? null : skeleton[p].name)) throw new InvalidDataException($"Bone parent differs: {mesh[i].name}");
        }
        return map;
    }

    // UE compressed scale offsets: one (offset, count) strip per compressed track; offset -1 = no scale keys.
    public static bool HasScale(int[]? offsets, int stripSize, int track) =>
        track >= 0 && offsets is { Length: > 0 } && (track + 1) * stripSize <= offsets.Length && offsets[track * stripSize] >= 0;

    public static void Json(string path, object value) =>
        File.WriteAllText(path, JsonConvert.SerializeObject(value, Formatting.Indented));

    public static void Mesh(string path, Vertex[] vertices, uint[] indices)
    {
        if (indices.Length % 3 != 0 || indices.Any(i => i >= vertices.Length))
            throw new InvalidDataException("Invalid triangle indices");
        using var w = new BinaryWriter(File.Create(path));
        w.Write(Encoding.ASCII.GetBytes("MW5M")); w.Write(1);
        w.Write(vertices.Length); w.Write(indices.Length);
        foreach (var v in vertices)
        {
            Floats(w, v.position, 3); Floats(w, v.normal, 3); Floats(w, v.uv, 2);
            w.Write(v.influences.Length);
            foreach (var i in v.influences) { w.Write(i.bone); w.Write(i.weight); }
        }
        foreach (var i in indices) w.Write(i);
    }

    public static void Animation(string path, Clip clip)
    {
        using var w = new BinaryWriter(File.Create(path));
        w.Write(Encoding.ASCII.GetBytes("MW5A")); w.Write(1);
        w.Write(clip.frames); w.Write(clip.fps); w.Write(clip.tracks.Length);
        foreach (var t in clip.tracks)
        {
            w.Write(t.bone);
            WriteChannel(w, t.translation, 3); WriteChannel(w, t.rotation, 4); WriteChannel(w, t.scale, 3);
        }
    }

    static void WriteChannel(BinaryWriter w, Channel c, int width)
    {
        if (c.times.Length != c.values.Length) throw new InvalidDataException("Key/time mismatch");
        w.Write(c.times.Length);
        for (int i = 0; i < c.times.Length; i++)
        { w.Write(c.times[i]); Floats(w, c.values[i], width); }
    }

    static void Floats(BinaryWriter w, float[] values, int width)
    {
        if (values.Length != width || values.Any(x => !float.IsFinite(x)))
            throw new InvalidDataException("Invalid native vector");
        foreach (var x in values) w.Write(x);
    }

    public static string Id(string path) => Convert.ToHexString(
        System.Security.Cryptography.SHA256.HashData(Encoding.UTF8.GetBytes(path))).ToLowerInvariant();

    // Shared timing conversion: CUE tracks contain frame positions, not seconds.
    public static Channel Keys(float[][] values, float[] times, float fps, int frames = 0)
    {
        if (!(fps > 0) || !float.IsFinite(fps)) throw new InvalidDataException("Invalid frame rate");
        if (values.Length > 1 && times.Length != 0 && times.Length != values.Length)
            throw new InvalidDataException("Unsupported shared time array");
        return new Channel(Enumerable.Range(0, values.Length)
            .Select(i => values.Length == 1 ? 0 : (times.Length == 0 ?
                i * (frames > 0 ? (float)frames / values.Length : 1) : times[i]) / fps).ToArray(), values);
    }

    // The streak loop of tools/mw5_mechs/bake_extras.py for grime and rust together, bit for bit SciPy's
    // map_coordinates(order=1, mode="nearest") on float32: weights and sums in double, (value*wy)*wx, rows before columns,
    // the second weight is 1 - the first, and a tap past the last row or column repeats the edge.
    // In:  int32 height, width, steps, count, float32 decay, then int32 pixel[count], float32 y[count], x[count] (where each
    //      flowing pixel reads from) and float32 seeds[height*width][2]. Out: float32 result[height*width][2].
    // Every other pixel keeps its seed. A pixel's two float32 values travel as one 8-byte double.
    // A step computes only the pixels whose four taps hold other bits than a step ago; the rest would repeat themselves.
    public static void Streaks(Stream input, Stream output, int threads)
    {
        T[] Read<T>(int count) where T : unmanaged
        {
            var values = new T[count];
            input.ReadExactly(MemoryMarshal.AsBytes(values.AsSpan()));
            return values;
        }
        threads = Math.Clamp(threads, 1, Environment.ProcessorCount);
        var head = Read<int>(4);
        int h = head[0], w = head[1], steps = head[2], count = head[3];
        if (h < 2 || w < 2 || steps < 0 || count < 0 || count > (long)h * w) throw new InvalidDataException("Invalid streak header");
        float decay = Read<float>(1)[0];
        int[] at = Read<int>(count), from = new int[count], right = new int[count], below = new int[count];
        float[] y = Read<float>(count), x = Read<float>(count);
        double[] fy = new double[count], fx = new double[count];
        var seeds = Read<double>(checked(h * w));
        for (int i = 0; i < count; i++)
        {
            if ((uint)at[i] >= (uint)seeds.Length || !float.IsFinite(y[i]) || !float.IsFinite(x[i])) throw new InvalidDataException("Invalid streak pixel");
            // SciPy's rule: weights from the coordinate as it is, each tap index held inside the picture on its own.
            double top = Math.Floor(y[i]), left = Math.Floor(x[i]);
            int row = (int)Math.Clamp(top, -1, h - 1), column = (int)Math.Clamp(left, -1, w - 1);
            int r = Math.Max(row, 0), c = Math.Max(column, 0);
            (right[i], below[i]) = (Math.Min(column + 1, w - 1) - c, (Math.Min(row + 1, h - 1) - r) * w);
            (from[i], fy[i], fx[i]) = (r * w + c, y[i] - top, x[i] - left);
        }
        var current = (double[])seeds.Clone();
        var next = (double[])seeds.Clone();
        byte[] changed = new byte[seeds.Length], changes = new byte[seeds.Length];
        Array.Fill(changed, (byte)1);
        int parts = threads * 4;
        var options = new ParallelOptions { MaxDegreeOfParallelism = threads };
        for (int step = 0; step < steps; step++)
        {
            Parallel.For(0, parts, options, p => StreakStep(current, next, seeds, changed, changes, at, from, right, below, fy, fx,
                decay, (int)((long)count * p / parts), (int)((long)count * (p + 1) / parts)));
            if (step == 0) Array.Clear(changed);   // only pixels in at[] ever change
            (current, next) = (next, current);
            (changed, changes) = (changes, changed);
        }
        output.Write(MemoryMarshal.AsBytes(current.AsSpan()));
        output.Flush();
    }

    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    static void StreakStep(double[] current, double[] next, double[] seeds, byte[] changed, byte[] changes, int[] at, int[] from,
        int[] right, int[] below, double[] fy, double[] fx, float decay, int begin, int end)
    {
        var fade = Vector128.Create(decay);
        for (int i = begin; i < end; i++)
        {
            int o = from[i], e = right[i], s = below[i], a = at[i];
            if ((changed[o] | changed[o + e] | changed[o + s] | changed[o + s + e]) == 0)
            { next[a] = current[a]; changes[a] = 0; continue; }
            double north = 1 - fy[i], west = 1 - fx[i], south = 1 - north, east = 1 - west;
            var sum = Pair(current[o]) * north * west + Pair(current[o + e]) * north * east
                + Pair(current[o + s]) * south * west + Pair(current[o + s + e]) * south * east;
            var flowed = Vector128.Narrow(sum, sum) * fade;
            double value = Vector128.Max(Vector128.CreateScalarUnsafe(seeds[a]).AsSingle(), flowed).AsDouble().ToScalar();
            next[a] = value;
            changes[a] = BitConverter.DoubleToInt64Bits(value) == BitConverter.DoubleToInt64Bits(current[a]) ? (byte)0 : (byte)1;
        }
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    static Vector128<double> Pair(double twoFloats) => Vector128.WidenLower(Vector128.CreateScalarUnsafe(twoFloats).AsSingle());

    // Synthetic fixture exercises the production writers, no game data needed.
    public static void Fixture(string dir)
    {
        Directory.CreateDirectory(Path.Combine(dir, "clips"));
        Json(Path.Combine(dir, "skeleton.json"), new { version = 1, space = "UE_LH_Z_UP_CM", bones = new[] {
            new Bone("root", -1, [100,200,300], [0,0,0,1], [1,1,1]),
            new Bone("weapon", 0, [0,0,100], [0,0,0,1], [1,1,1]) } });
        Mesh(Path.Combine(dir, "mesh.bin"), [
            new([0,0,0], [0,0,1], [0,0], [new(0,1)]),
            new([100,0,0], [0,0,1], [1,0], [new(0,.25f),new(1,.75f)]),
            new([0,100,0], [0,0,1], [0,1], [new(1,1)])], [0,1,2]);
        var empty = new Channel([], []);
        Animation(Path.Combine(dir, "clips", "turn.bin"), new(3, 2, [new(1,
            Keys([[0,0,100],[0,0,200]], [0,2], 2),
            Keys([[0,0,0,1],[0,0,.70710677f,.70710677f]], [0,2], 2), empty)]));
        Json(Path.Combine(dir, "sockets.json"), new[] { new {
            name="muzzle", bone="weapon", translation=new[]{0f,0,50}, rotation=new[]{0f,0,0,1}, scale=new[]{1f,1,1} } });
        // A static mesh row (cockpit glass shape): one influence on bone 0, two sections, the --static writer's layout.
        Directory.CreateDirectory(Path.Combine(dir, "statics"));
        Mesh(Path.Combine(dir, "statics", "glass.bin"), [
            new([0,0,0], [0,0,1], [0,0], [new(0,1)]), new([200,0,0], [0,0,1], [1,0], [new(0,1)]),
            new([0,100,0], [0,0,1], [0,1], [new(0,1)]), new([200,100,50], [0,0,1], [1,1], [new(0,1)])], [0,1,2,2,1,3]);
        Json(Path.Combine(dir, "statics.json"), new[] { new { asset="/Game/Fixture/Glass_STM.Glass_STM", file="statics/glass.bin",
            space="UE_LH_Z_UP_CM", slots=new[] { new { slot="glass", material="/Game/Fixture/Glass_MTL" } },
            sections=new[] { new { material=0, firstIndex=0, indexCount=3 }, new { material=0, firstIndex=3, indexCount=3 } } } });
        Json(Path.Combine(dir, "materials.json"), Array.Empty<object>());
        Json(Path.Combine(dir, "loadout.json"), Array.Empty<object>());
        Json(Path.Combine(dir, "bridge.json"), Array.Empty<object>());
        if (Keys([[1,2,3]], [17,21], 30).times[0] != 0) throw new Exception("constant time");
        if (Math.Abs(Keys([[1,2,3],[4,5,6]], [], 30, 6).times[1]-.1f) > 1e-6f)
            throw new Exception("uniform sparse time");
        try { Keys([[1,2,3],[4,5,6]], [1], 30); throw new Exception("bad timing accepted"); }
        catch (InvalidDataException) { }
        var mesh = new[] { ("root", -1), ("a", 0) };
        var wide = new[] { ("root", -1), ("virtual", 0), ("a", 0), ("b", 2) };
        if (!BindBones(mesh, wide).SequenceEqual([0, 2])) throw new Exception("bone remap by name");
        var headless = new[] { ("root", -1), ("a", 0), ("COCKPIT", 1) };
        if (!BindBones(headless, wide, ["COCKPIT"]).SequenceEqual([0, 2, -1])) throw new Exception("optional leaf bone missing from clips");
        try { BindBones(headless, wide); throw new Exception("missing bone accepted without the optional list"); } catch (InvalidDataException) { }
        try { BindBones([("root", -1), ("COCKPIT", 0), ("a", 1)], wide, ["COCKPIT"]); throw new Exception("optional bone with a child accepted"); } catch (InvalidDataException) { }
        foreach (var bad in new[] { new[] { ("root", -1), ("a", 1) }, new[] { ("root", -1), ("b", 0) } })
            try { BindBones(bad, wide); throw new Exception("bad bone binding accepted"); } catch (InvalidDataException) { }
        if (HasScale([-1, 0, 4, 2], 2, 0) || !HasScale([-1, 0, 4, 2], 2, 1) || HasScale([-1, 0], 2, 1) || HasScale(null, 2, 0) || HasScale([4, 2], 2, -1))
            throw new Exception("authored vs absent scale");
        Console.WriteLine("PASS native writers and key timing; synthetic fixture emitted");
    }
}
