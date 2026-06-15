namespace GeekMagicClaudeUsageTray;

internal static class CompanionIntervals
{
    private static readonly int[] AllowedIntervalMinutes = [1, 5, 10];

    public static int NormalizeIntervalMs(int value)
    {
        if (value <= 0)
        {
            return (int)TimeSpan.FromMinutes(5).TotalMilliseconds;
        }

        int closest = AllowedIntervalMinutes[0] * 60 * 1000;
        int closestDistance = Math.Abs(value - closest);
        foreach (int minutes in AllowedIntervalMinutes)
        {
            int candidate = minutes * 60 * 1000;
            int distance = Math.Abs(value - candidate);
            if (distance < closestDistance)
            {
                closest = candidate;
                closestDistance = distance;
            }
        }

        return closest;
    }

    public static int NextAlignedDelayMs(int intervalMs, DateTimeOffset now)
    {
        int normalized = NormalizeIntervalMs(intervalMs);
        long remainder = now.ToUnixTimeMilliseconds() % normalized;
        return remainder == 0 ? normalized : (int)(normalized - remainder);
    }
}
