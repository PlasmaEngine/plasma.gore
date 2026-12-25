using PlasmaBuild.Core.Configuration;
using PlasmaBuild.Core.Rules;

public class GoreTestModule : ModuleRules
{
    public GoreTestModule(BuildContext context) : base(context)
    {
        PlasmaPackageSdk.ConfigurePackageModule(this, context, "Tests/GoreTest", "GoreTestPCH.h", "BUILDSYSTEM_BUILDING_GORETEST_LIB");
        PlasmaPackageSdk.AddPackagePluginImport(this, context, "Source/GorePlugin", "plGorePlugin");

        // the scene test gives its characters hitboxes and ragdolls
        PlasmaPackageSdk.ConfigureJoltSibling(this, context);
    }
}
