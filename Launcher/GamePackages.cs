using System.IO;
using System.Runtime.InteropServices;
using System.Text;

namespace MinecraftClient.Launcher;

internal static class GamePackages
{
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    internal static extern int GetPackagesByPackageFamily(string packageFamilyName, ref uint count,
        [Out] nint[]? packageFullNames, ref uint bufferLength, nint buffer);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    private static extern int GetPackagePathByFullName(string package, ref uint length, StringBuilder path);

    // Notice artwork can use a newer registered game font even when the game
    // failed version validation. Never use a path from the rejected process.
    internal static IEnumerable<string> MojanglesFiles(string family)
    {
        const int insufficientBuffer = 122;
        uint count = 0, length = 0;
        if (GetPackagesByPackageFamily(family, ref count, null, ref length, 0) != insufficientBuffer)
            yield break;

        var names = new nint[count];
        var buffer = Marshal.AllocHGlobal(checked((int)length * sizeof(char)));
        try
        {
            // The name pointers refer to this buffer. A concurrent package
            // update can invalidate the size query, so fail back to a system font.
            if (GetPackagesByPackageFamily(family, ref count, names, ref length, buffer) != 0)
                yield break;
            var path = new StringBuilder(32768);
            for (var i = 0; i < count; ++i)
            {
                if (Marshal.PtrToStringUni(names[i]) is not { } package) continue;
                var capacity = (uint)path.Capacity;
                if (GetPackagePathByFullName(package, ref capacity, path) == 0)
                    yield return Path.Combine(path.ToString(), @"data\fonts\Mojangles.ttf");
            }
        }
        finally { Marshal.FreeHGlobal(buffer); }
    }
}
