#include <GorePlugin/GorePCH.h>

#include <GorePlugin/Kernel/GoreSplitter.h>

plUInt32 plGoreSplitter::CutEdge(plUInt32 a, plUInt32 b, float fA, float fB)
{
  bool bExisted = false;
  plUInt32& uiVertex = m_CutEdges.FindOrAdd(plGoreMath::EdgeKey(a, b), &bExisted);
  if (bExisted)
    return uiVertex;

  // always from the lower index, so the result does not depend on which triangle asks first
  if (a > b)
  {
    plMath::Swap(a, b);
    plMath::Swap(fA, fB);
  }

  const plGoreVertex vertex = plGoreMath::Mix(GetVertex(a), GetVertex(b), plMath::Clamp(fA / (fA - fB), 0.0f, 1.0f));

  uiVertex = plGoreIndex::Made(m_Vertices.GetCount());
  m_Vertices.PushBack(vertex);
  return uiVertex;
}
