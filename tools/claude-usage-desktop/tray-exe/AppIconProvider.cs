using System.Drawing;

namespace GeekMagicClaudeUsageTray;

internal static class AppIconProvider
{
    public static Icon Load()
    {
        if (Icon.ExtractAssociatedIcon(Application.ExecutablePath) is Icon extracted)
        {
            using (extracted)
            {
                return (Icon)extracted.Clone();
            }
        }

        return (Icon)SystemIcons.Application.Clone();
    }
}
