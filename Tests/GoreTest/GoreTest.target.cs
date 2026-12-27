using PlasmaBuild.Core.Configuration;
using PlasmaBuild.Core.Rules;

/// Headless checks for the cutting and carving code on generated characters. A console program without a window:
/// run it with the SDK's Binaries/<platform>_<config> directory on PATH.
public class GoreTestTarget : TargetRules
{
    public GoreTestTarget(BuildContext context) : base(context)
    {
        Type = TargetType.Executable;
        OutputName = "GoreTest";
        OutputDirectory = PlasmaPackageSdk.PackageBinaryDirectory(context);
        UsePCHFiles = false;
        UseUnityBuild = false;
        TargetDependencies.Add("GorePlugin");
        ExtraModules.Add("GoreTestModule");
    }
}
