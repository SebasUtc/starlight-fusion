using System;
using System.IO;
using System.IO.Compression;
class Program {
    static int Main(string[] args) {
        var lumaFile = args[0];
        var lumaJson = args[1];
        var modDll = args[2];
        File.Delete(lumaFile);
        using (var fs = File.OpenWrite(lumaFile)) {
            var zip = new ZipArchive(fs, ZipArchiveMode.Create);
            var e1 = zip.CreateEntry("luma.json");
            using (var ds = e1.Open())
            using (var ss = new FileStream(lumaJson, FileMode.Open, FileAccess.Read))
                ss.CopyTo(ds);
            var e2 = zip.CreateEntry("code/windows-x64/mod.dll");
            using (var ds = e2.Open())
            using (var ss = new FileStream(modDll, FileMode.Open, FileAccess.Read))
                ss.CopyTo(ds);
            zip.Dispose();
        }
        Console.WriteLine("DONE");
        return 0;
    }
}