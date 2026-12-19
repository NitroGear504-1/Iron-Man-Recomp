using System;
using System.IO;

class Compare {
    static (byte[] data, int w, int h, int off) LoadPpm(string path) {
        byte[] bytes = File.ReadAllBytes(path);
        string header = System.Text.Encoding.ASCII.GetString(bytes, 0, 128);
        var match = System.Text.RegularExpressions.Regex.Match(header, @"^P6\s+(\d+)\s+(\d+)\s+(\d+)\s");
        int w = int.Parse(match.Groups[1].Value);
        int h = int.Parse(match.Groups[2].Value);
        int off = match.Value.Length;
        return (bytes, w, h, off);
    }

    static void Main(string[] args) {
        var A = LoadPpm(args[0]);
        var B = LoadPpm(args[1]);
        int w = A.w, h = A.h;
        long pixels = (long)w * h;
        double sumA = 0, sumB = 0, diffSum = 0;
        int diffCount = 0, maxDiff = 0;
        for (long i = 0; i < pixels; i++) {
            long ja = A.off + 3 * i;
            long jb = B.off + 3 * i;
            double la = 0.2126 * A.data[ja] + 0.7152 * A.data[ja+1] + 0.0722 * A.data[ja+2];
            double lb = 0.2126 * B.data[jb] + 0.7152 * B.data[jb+1] + 0.0722 * B.data[jb+2];
            sumA += la; sumB += lb;
            int dr = Math.Abs(A.data[ja] - B.data[jb]);
            int dg = Math.Abs(A.data[ja+1] - B.data[jb+1]);
            int db = Math.Abs(A.data[ja+2] - B.data[jb+2]);
            int d = (dr + dg + db) / 3;
            diffSum += d;
            if (d > 10) diffCount++;
            if (d > maxDiff) maxDiff = d;
        }
        Console.WriteLine($"A: {A.w}x{A.h} meanLuma={sumA/pixels:F2}");
        Console.WriteLine($"B: {B.w}x{B.h} meanLuma={sumB/pixels:F2}");
        Console.WriteLine($"Ratio: {sumB/sumA:F3}");
        Console.WriteLine($"MeanAbsDiff: {diffSum/pixels:F2}");
        Console.WriteLine($"Pixels>10: {diffCount} ({(double)diffCount/pixels:P2})");
        Console.WriteLine($"MaxDiff: {maxDiff}");
    }
}