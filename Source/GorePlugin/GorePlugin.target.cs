using PlasmaBuild.Core.Configuration;
using PlasmaBuild.Core.Rules;

public class GorePluginTarget : TargetRules
{
    public GorePluginTarget(BuildContext context) : base(context)
    {
        Type = TargetType.SharedLibrary;
        OutputName = "plGorePlugin";
        OutputDirectory = PlasmaPackageSdk.PackageBinaryDirectory(context);
        UsePCHFiles = true;
        UseUnityBuild = true;
        UseAdaptiveUnityBuild = true;
        UseIncrementalLinking = true;
        ExtraModules.Add("GorePluginModule");
    }
}
