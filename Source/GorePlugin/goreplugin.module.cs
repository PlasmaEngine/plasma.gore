using PlasmaBuild.Core.Configuration;
using PlasmaBuild.Core.Rules;

public class GorePluginModule : ModuleRules
{
    public GorePluginModule(BuildContext context) : base(context)
    {
        PlasmaPackageSdk.ConfigurePackageModule(this, context, "Source/GorePlugin", "GorePCH.h", "BUILDSYSTEM_BUILDING_GOREPLUGIN_LIB");

        // ragdolls lose limbs and loose pieces fall through plasma.jolt, which must be built beside this package
        PlasmaPackageSdk.ConfigureJoltSibling(this, context);
    }
}
