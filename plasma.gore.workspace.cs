// #pl-version 1

using PlasmaBuild.Core.Configuration;
using PlasmaBuild.Core.Rules;

public class PlasmaGoreWorkspace : WorkspaceRules
{
    public PlasmaGoreWorkspace(BuildContext context) : base(context)
    {
        TargetNames.Add("GorePlugin");
        TargetNames.Add("GoreTest");
    }
}
