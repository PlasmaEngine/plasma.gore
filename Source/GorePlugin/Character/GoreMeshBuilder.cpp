#include <GorePlugin/GorePCH.h>

#include <GorePlugin/Character/GoreMeshBuilder.h>
#include <GorePlugin/Kernel/GoreMath.h>

namespace
{
  using GoreInfluence = plMeshDeformationData::Influence;
  using GoreMorphDelta = plMeshDeformationData::MorphDelta;

  /// Vertices this close to the skin of the asset move exactly like it. Farther ones are walls with bones of their own.
  constexpr float s_fGoreSkinTolerance = 0.001f;

  constexpr plMeshVertexStreamType::Enum s_GoreAllStreams[] = {
    plMeshVertexStreamType::Position,
    plMeshVertexStreamType::NormalTangentAndTexCoord0,
    plMeshVertexStreamType::TexCoord1,
    plMeshVertexStreamType::Color0,
    plMeshVertexStreamType::Color1,
    plMeshVertexStreamType::SkinningData,
  };

  /// A corner of a triangle, looked up in the asset or among the vertices of the cutter.
  struct GoreCorner
  {
    const plGoreVertex* m_pMade = nullptr; ///< null for an untouched vertex of the asset
    plUInt32 m_uiSource[3];
    float m_fWeight[3];
    plUInt32 m_uiSourceCount = 0;
    plUInt32 m_uiMainSource = 0;
    bool m_bOnSkin = true;
  };

  GoreCorner ReadGoreCorner(const plGoreMeshData& mesh, plArrayPtr<const plGoreVertex> vertices, plUInt32 uiIndex)
  {
    GoreCorner corner;

    if (!plGoreIndex::IsMade(uiIndex))
    {
      corner.m_uiSource[0] = uiIndex;
      corner.m_fWeight[0] = 1.0f;
      corner.m_uiSourceCount = 1;
      corner.m_uiMainSource = uiIndex;
      return corner;
    }

    const plGoreVertex& vertex = vertices[plGoreIndex::Raw(uiIndex)];
    corner.m_pMade = &vertex;

    plVec3 vOnSkin = plVec3::MakeZero();
    float fMostWeight = -1.0f;
    for (plUInt32 k = 0; k < 3; ++k)
    {
      if (vertex.m_fSourceWeight[k] <= 0.0f)
        continue;

      corner.m_uiSource[corner.m_uiSourceCount] = vertex.m_uiSource[k];
      corner.m_fWeight[corner.m_uiSourceCount] = vertex.m_fSourceWeight[k];
      ++corner.m_uiSourceCount;

      vOnSkin += mesh.m_Vertices.GetPosition(vertex.m_uiSource[k]) * vertex.m_fSourceWeight[k];
      if (vertex.m_fSourceWeight[k] > fMostWeight)
      {
        fMostWeight = vertex.m_fSourceWeight[k];
        corner.m_uiMainSource = vertex.m_uiSource[k];
      }
    }

    corner.m_bOnSkin = (vOnSkin - vertex.m_vPosition).GetLengthSquared() < plMath::Square(s_fGoreSkinTolerance);
    return corner;
  }

  void AddGoreInfluence(plHybridArray<GoreInfluence, 16>& ref_influences, plUInt32 uiBone, float fWeight)
  {
    if (fWeight <= 0.0f)
      return;

    for (GoreInfluence& influence : ref_influences)
    {
      if (influence.m_uiBone == uiBone)
      {
        influence.m_fWeight += fWeight;
        return;
      }
    }

    GoreInfluence& influence = ref_influences.ExpandAndGetRef();
    influence.m_uiBone = uiBone;
    influence.m_fWeight = fWeight;
  }

  void GatherGoreInfluences(const plGoreMeshData& mesh, const GoreCorner& corner, plHybridArray<GoreInfluence, 16>& out_influences)
  {
    out_influences.Clear();
    const plMeshDeformationData& deformation = mesh.m_Deformation;

    if (corner.m_bOnSkin && deformation.HasInfluences())
    {
      for (plUInt32 k = 0; k < corner.m_uiSourceCount; ++k)
      {
        const plUInt32 uiSource = corner.m_uiSource[k];
        for (plUInt32 i = deformation.m_InfluenceOffsets[uiSource]; i < deformation.m_InfluenceOffsets[uiSource + 1]; ++i)
          AddGoreInfluence(out_influences, deformation.m_Influences[i].m_uiBone, deformation.m_Influences[i].m_fWeight * corner.m_fWeight[k]);
      }
      return;
    }

    if (corner.m_pMade != nullptr)
    {
      for (plUInt32 k = 0; k < 4; ++k)
        AddGoreInfluence(out_influences, corner.m_pMade->m_uiBone[k], corner.m_pMade->m_fBoneWeight[k]);
      return;
    }

    const plVec4U16 bones = mesh.m_Vertices.GetBoneIndices(corner.m_uiMainSource);
    const plVec4 vWeights = mesh.m_Vertices.GetBoneWeights(corner.m_uiMainSource);
    for (plUInt32 k = 0; k < 4; ++k)
      AddGoreInfluence(out_influences, bones.GetData()[k], vWeights.GetData()[k]);
  }

  void GatherGoreMorphs(const plGoreMeshData& mesh, const GoreCorner& corner, plHybridArray<GoreMorphDelta, 16>& out_deltas)
  {
    out_deltas.Clear();
    const plMeshDeformationData& deformation = mesh.m_Deformation;
    if (!deformation.HasMorphTargets())
      return;

    for (plUInt32 k = 0; k < corner.m_uiSourceCount; ++k)
    {
      const plUInt32 uiSource = corner.m_uiSource[k];
      for (plUInt32 i = deformation.m_MorphOffsets[uiSource]; i < deformation.m_MorphOffsets[uiSource + 1]; ++i)
      {
        const GoreMorphDelta& source = deformation.m_MorphDeltas[i];

        GoreMorphDelta* pDelta = nullptr;
        for (GoreMorphDelta& delta : out_deltas)
        {
          if (delta.m_uiChannel == source.m_uiChannel)
            pDelta = &delta;
        }
        if (pDelta == nullptr)
        {
          pDelta = &out_deltas.ExpandAndGetRef();
          *pDelta = GoreMorphDelta();
          pDelta->m_uiChannel = source.m_uiChannel;
        }

        pDelta->m_vPosition += source.m_vPosition * corner.m_fWeight[k];

        // the skin's bending says nothing about the light on a wall below it
        if (corner.m_bOnSkin)
          pDelta->m_vNormal += source.m_vNormal * corner.m_fWeight[k];
      }
    }
  }

  /// The renderer turns the triangles of mirrored characters around. A frozen piece has no mirrored transform any more, so
  /// its triangles have to be turned around here.
  bool IsGorePoseMirrored(const plGoreFrozenPose& pose)
  {
    for (const plMat4& mBone : pose.m_Bones)
    {
      const float fDeterminant = mBone.GetRotationalPart().GetDeterminant();
      if (fDeterminant != 0.0f)
        return fDeterminant < 0.0f;
    }
    return false;
  }

  /// Collects the corners of triangles as vertices of a new mesh, each one once.
  class GoreMeshAssembler
  {
  public:
    /// \param pPose freezes the vertices in this pose
    GoreMeshAssembler(const plGoreMeshData& mesh, plArrayPtr<const plGoreVertex> vertices, const plGoreFrozenPose* pPose = nullptr)
      : m_Mesh(mesh)
      , m_MadeVertices(vertices)
      , m_pPose(pPose)
      , m_bMirrored(pPose != nullptr && IsGorePoseMirrored(*pPose))
      , m_bFlip(mesh.m_pBody->IsWindingFlipped() != m_bMirrored)
    {
    }

    bool IsEmpty() const { return m_Triangles.IsEmpty(); }
    plUInt32 GetTriangleCount() const { return m_Triangles.GetCount(); }

    void AddTriangle(const plUInt32* pCorners, plUInt8 uiSurface = 0)
    {
      plVec3U32& triangle = m_Triangles.ExpandAndGetRef();
      triangle.x = AddVertex(pCorners[0], uiSurface);
      triangle.y = AddVertex(pCorners[m_bFlip ? 2 : 1], uiSurface);
      triangle.z = AddVertex(pCorners[m_bFlip ? 1 : 2], uiSurface);
    }

    /// Every stream of the asset, interpolated between its vertices.
    void WriteSkinVertices(plMeshBufferResourceDescriptor& out_buffer) const
    {
      const plMeshVertexStreamConfig& streams = m_Mesh.m_Vertices.GetVertexStreamConfig();
      for (plMeshVertexStreamType::Enum stream : s_GoreAllStreams)
      {
        if (streams.HasStream(stream) && (m_pPose == nullptr || stream != plMeshVertexStreamType::SkinningData))
          out_buffer.AddStream(stream, streams.m_bUseHighPrecision);
      }

      AllocateAndWriteTriangles(out_buffer);

      for (plUInt32 v = 0; v < m_Vertices.GetCount(); ++v)
      {
        const GoreCorner corner = ReadGoreCorner(m_Mesh, m_MadeVertices, m_Vertices[v].m_uiIndex);
        CopySourceVertex(corner.m_uiMainSource, v, out_buffer);

        if (corner.m_pMade != nullptr)
          WriteMadeSkinVertex(corner, v, out_buffer);
        if (m_pPose != nullptr)
          FreezeVertex(corner, *m_pPose, v, out_buffer);
      }
    }

    /// The layout GoreFlesh.plShader reads.
    void WriteFleshVertices(plMeshBufferResourceDescriptor& out_buffer) const
    {
      out_buffer.AddStream(plMeshVertexStreamType::Position, true);
      out_buffer.AddStream(plMeshVertexStreamType::NormalTangentAndTexCoord0, true);
      out_buffer.AddStream(plMeshVertexStreamType::Color0, true);
      if (m_pPose == nullptr)
        out_buffer.AddStream(plMeshVertexStreamType::SkinningData, true);

      AllocateAndWriteTriangles(out_buffer);

      for (plUInt32 v = 0; v < m_Vertices.GetCount(); ++v)
      {
        const GoreCorner corner = ReadGoreCorner(m_Mesh, m_MadeVertices, m_Vertices[v].m_uiIndex);
        const plGoreVertex& vertex = *corner.m_pMade;

        plVec3 vTangent, vBitangent;
        plGoreMath::MakeBasis(vertex.m_vNormal, vTangent, vBitangent);

        out_buffer.SetPosition(v, vertex.m_vPosition);
        out_buffer.SetNormal(v, vertex.m_vNormal);
        out_buffer.SetTangent(v, vTangent.GetAsVec4(1.0f));
        out_buffer.SetTexCoord0(v, plVec2(plGoreSurface::ToTexCoord(m_Vertices[v].m_uiSurface), vertex.m_fValue));
        out_buffer.SetColor0(v, plColor(vertex.m_vLocal.x, vertex.m_vLocal.y, vertex.m_vLocal.z, 1.0f));

        if (m_pPose != nullptr)
          FreezeVertex(corner, *m_pPose, v, out_buffer);
        else
          WriteBones(vertex, v, out_buffer);
      }
    }

    /// What the vertices need beyond their streams to move exactly like the asset.
    void WriteDeformation(plMeshResourceDescriptor& out_mesh) const
    {
      const plMeshDeformationData& source = m_Mesh.m_Deformation;
      if (source.IsEmpty())
        return;

      plMeshDeformationData result;
      const bool bInfluences = source.HasInfluences();
      const plUInt32 uiVertices = m_Vertices.GetCount();

      if (bInfluences)
      {
        result.m_InfluenceOffsets.Reserve(uiVertices + 1);
        result.m_InfluenceOffsets.PushBack(0);
      }
      result.m_MorphOffsets.Reserve(uiVertices + 1);
      result.m_MorphOffsets.PushBack(0);

      plHybridArray<GoreInfluence, 16> influences;
      plHybridArray<GoreMorphDelta, 16> deltas;

      for (const Vertex& vertex : m_Vertices)
      {
        const GoreCorner corner = ReadGoreCorner(m_Mesh, m_MadeVertices, vertex.m_uiIndex);

        if (bInfluences)
        {
          GatherGoreInfluences(m_Mesh, corner, influences);
          result.m_Influences.PushBackRange(influences);
          result.m_InfluenceOffsets.PushBack(result.m_Influences.GetCount());
        }

        GatherGoreMorphs(m_Mesh, corner, deltas);
        result.m_MorphDeltas.PushBackRange(deltas);
        result.m_MorphOffsets.PushBack(result.m_MorphDeltas.GetCount());
      }

      if (result.m_MorphDeltas.IsEmpty())
      {
        result.m_MorphOffsets.Clear();
      }
      else
      {
        result.m_MorphChannels = source.m_MorphChannels;
        result.m_DefaultMorphWeights = source.m_DefaultMorphWeights;
        result.m_fMaxMorphOffset = source.m_fMaxMorphOffset;
      }

      if (!result.IsEmpty())
        out_mesh.DeformationData() = std::move(result);
    }

  private:
    struct Vertex
    {
      PL_DECLARE_POD_TYPE();

      plUInt32 m_uiIndex;
      plUInt32 m_uiSurface;
    };

    plUInt32 AddVertex(plUInt32 uiIndex, plUInt8 uiSurface)
    {
      const plUInt64 uiKey = plUInt64(uiSurface) << 32 | uiIndex;

      plUInt32 uiVertex = 0;
      if (m_VertexMap.TryGetValue(uiKey, uiVertex))
        return uiVertex;

      uiVertex = m_Vertices.GetCount();
      m_VertexMap.Insert(uiKey, uiVertex);

      Vertex& vertex = m_Vertices.ExpandAndGetRef();
      vertex.m_uiIndex = uiIndex;
      vertex.m_uiSurface = uiSurface;
      return uiVertex;
    }

    void AllocateAndWriteTriangles(plMeshBufferResourceDescriptor& out_buffer) const
    {
      out_buffer.AllocateStreams(m_Vertices.GetCount(), plGALPrimitiveTopology::Triangles, m_Triangles.GetCount());

      for (plUInt32 t = 0; t < m_Triangles.GetCount(); ++t)
        out_buffer.SetTriangleIndices(t, m_Triangles[t].x, m_Triangles[t].y, m_Triangles[t].z);
    }

    void CopySourceVertex(plUInt32 uiSource, plUInt32 uiTarget, plMeshBufferResourceDescriptor& out_buffer) const
    {
      const plMeshVertexStreamConfig& streams = out_buffer.GetVertexStreamConfig();
      for (plMeshVertexStreamType::Enum stream : s_GoreAllStreams)
      {
        if (!streams.HasStream(stream))
          continue;

        const plUInt32 uiSize = streams.GetStreamElementSize(stream);
        const plArrayPtr<const plUInt8> source = m_Mesh.m_Vertices.GetVertexBufferData(stream);
        plMemoryUtils::RawByteCopy(out_buffer.GetVertexBufferData(stream).GetData() + uiTarget * uiSize, source.GetPtr() + uiSource * uiSize, uiSize);
      }
    }

    void WriteMadeSkinVertex(const GoreCorner& corner, plUInt32 uiTarget, plMeshBufferResourceDescriptor& out_buffer) const
    {
      const plMeshBufferResourceDescriptor& source = m_Mesh.m_Vertices;
      const plMeshVertexStreamConfig& streams = out_buffer.GetVertexStreamConfig();
      const plGoreVertex& vertex = *corner.m_pMade;

      plVec3 vTangent = plVec3::MakeZero();
      plVec2 vTexCoord0 = plVec2::MakeZero();
      plVec2 vTexCoord1 = plVec2::MakeZero();
      plColor color0(0, 0, 0, 0);
      plColor color1(0, 0, 0, 0);

      for (plUInt32 k = 0; k < corner.m_uiSourceCount; ++k)
      {
        const plUInt32 uiSource = corner.m_uiSource[k];
        const float fWeight = corner.m_fWeight[k];

        vTangent += source.GetTangent(uiSource).GetAsVec3() * fWeight;
        vTexCoord0 += source.GetTexCoord0(uiSource) * fWeight;
        if (streams.HasTexCoord1())
          vTexCoord1 += source.GetTexCoord1(uiSource) * fWeight;
        if (streams.HasColor0())
          color0 += source.GetColor0(uiSource) * fWeight;
        if (streams.HasColor1())
          color1 += source.GetColor1(uiSource) * fWeight;
      }

      out_buffer.SetPosition(uiTarget, vertex.m_vPosition);
      out_buffer.SetNormal(uiTarget, vertex.m_vNormal);
      out_buffer.SetTangent(uiTarget, MakeTangent(vTangent, vertex.m_vNormal, source.GetTangent(corner.m_uiMainSource).w));
      out_buffer.SetTexCoord0(uiTarget, vTexCoord0);
      if (streams.HasTexCoord1())
        out_buffer.SetTexCoord1(uiTarget, vTexCoord1);
      if (streams.HasColor0())
        out_buffer.SetColor0(uiTarget, color0);
      if (streams.HasColor1())
        out_buffer.SetColor1(uiTarget, color1);
      if (streams.HasSkinningData())
        WriteBones(vertex, uiTarget, out_buffer);
    }

    void WriteBones(const plGoreVertex& vertex, plUInt32 uiTarget, plMeshBufferResourceDescriptor& out_buffer) const
    {
      out_buffer.SetBoneIndices(uiTarget, plVec4U16(vertex.m_uiBone[0], vertex.m_uiBone[1], vertex.m_uiBone[2], vertex.m_uiBone[3]));
      out_buffer.SetBoneWeights(uiTarget, plVec4(vertex.m_fBoneWeight[0], vertex.m_fBoneWeight[1], vertex.m_fBoneWeight[2], vertex.m_fBoneWeight[3]));
    }

    /// Moves a vertex, whose streams hold the bind pose, to where the pose puts it.
    void FreezeVertex(const GoreCorner& corner, const plGoreFrozenPose& pose, plUInt32 uiTarget, plMeshBufferResourceDescriptor& out_buffer) const
    {
      plVec3 vPosition = out_buffer.GetPosition(uiTarget);
      plVec3 vNormal = out_buffer.GetNormal(uiTarget);
      const plVec4 vTangent = out_buffer.GetTangent(uiTarget);

      if (!pose.m_MorphWeights.IsEmpty())
      {
        plHybridArray<GoreMorphDelta, 16> deltas;
        GatherGoreMorphs(m_Mesh, corner, deltas);
        for (const GoreMorphDelta& delta : deltas)
        {
          const float fWeight = delta.m_uiChannel < pose.m_MorphWeights.GetCount() ? pose.m_MorphWeights[delta.m_uiChannel] : 0.0f;
          vPosition += delta.m_vPosition * fWeight;
          vNormal += delta.m_vNormal * fWeight;
        }
      }

      plHybridArray<GoreInfluence, 16> influences;
      GatherGoreInfluences(m_Mesh, corner, influences);

      plVec3 vFrozenPosition = plVec3::MakeZero();
      plVec3 vFrozenNormal = plVec3::MakeZero();
      plVec3 vFrozenTangent = plVec3::MakeZero();
      float fTotalWeight = 0.0f;

      for (const GoreInfluence& influence : influences)
      {
        if (influence.m_uiBone >= pose.m_Bones.GetCount())
          continue;

        const plMat4& mBone = pose.m_Bones[influence.m_uiBone];
        vFrozenPosition += mBone.TransformPosition(vPosition) * influence.m_fWeight;
        vFrozenNormal += mBone.TransformDirection(vNormal) * influence.m_fWeight;
        vFrozenTangent += mBone.TransformDirection(vTangent.GetAsVec3()) * influence.m_fWeight;
        fTotalWeight += influence.m_fWeight;
      }

      if (fTotalWeight > 0.0f)
        vFrozenPosition /= fTotalWeight;

      vFrozenNormal = plGoreMath::SafeNormalized(vFrozenNormal, plVec3(0, 0, 1));
      out_buffer.SetPosition(uiTarget, vFrozenPosition);
      out_buffer.SetNormal(uiTarget, vFrozenNormal);
      out_buffer.SetTangent(uiTarget, MakeTangent(vFrozenTangent, vFrozenNormal, m_bMirrored ? -vTangent.w : vTangent.w));
    }

    /// Right-angled to the normal, whatever interpolation did to it.
    static plVec4 MakeTangent(const plVec3& vTangent, const plVec3& vNormal, float fBitangentSign)
    {
      plVec3 vFallback, vUnused;
      plGoreMath::MakeBasis(vNormal, vFallback, vUnused);
      return plGoreMath::SafeNormalized(vTangent - vNormal * vNormal.Dot(vTangent), vFallback).GetAsVec4(fBitangentSign);
    }

    const plGoreMeshData& m_Mesh;
    plArrayPtr<const plGoreVertex> m_MadeVertices;
    const plGoreFrozenPose* const m_pPose;
    const bool m_bMirrored;
    const bool m_bFlip; ///< back to the direction the renderer expects

    plHashTable<plUInt64, plUInt32> m_VertexMap;
    plDynamicArray<Vertex> m_Vertices;
    plDynamicArray<plVec3U32> m_Triangles;
  };

  /// Adds a piece's triangles sub-mesh by sub-mesh, since each has its own material.
  void AddGoreSkin(const plGoreMeshData& mesh, const plGorePieceGeometry& piece, bool bWithWholeTriangles, GoreMeshAssembler& ref_assembler, plMeshResourceDescriptor& out_mesh)
  {
    const plGoreBody::Source& source = mesh.m_pBody->GetSource();

    for (plUInt32 m = 0; m < mesh.m_Materials.GetCount(); ++m)
      out_mesh.SetMaterial(m, mesh.m_Materials[m]);

    for (plUInt32 s = 0; s < mesh.m_SubMeshes.GetCount(); ++s)
    {
      const plUInt32 uiFirst = ref_assembler.GetTriangleCount();

      if (bWithWholeTriangles)
      {
        for (plUInt32 uiTriangle : piece.m_WholeTriangles)
        {
          if (source.m_SubMeshes[uiTriangle] == s)
            ref_assembler.AddTriangle(&source.m_Indices[uiTriangle * 3]);
        }
      }

      for (const plGoreTriangle& triangle : piece.m_Skin)
      {
        if (triangle.m_uiSubMesh == s)
          ref_assembler.AddTriangle(triangle.m_uiIndex);
      }

      const plUInt32 uiCount = ref_assembler.GetTriangleCount() - uiFirst;
      if (uiCount > 0)
        out_mesh.AddSubMesh(uiCount, uiFirst, mesh.m_SubMeshes[s].m_uiMaterialIndex);
    }
  }

  void AddGoreFlesh(const plGorePieceGeometry& piece, plStringView sMaterial, GoreMeshAssembler& ref_assembler, plMeshResourceDescriptor& out_mesh)
  {
    for (const plGoreTriangle& triangle : piece.m_Flesh)
      ref_assembler.AddTriangle(triangle.m_uiIndex, triangle.m_uiSurface);

    out_mesh.SetMaterial(0, sMaterial);
    if (!ref_assembler.IsEmpty())
      out_mesh.AddSubMesh(ref_assembler.GetTriangleCount(), 0, 0);
  }

  /// Lets the renderer treat a mesh around a cut like the character's own mesh.
  void CopyGoreSkinning(const plGoreMeshData& mesh, plMeshResourceDescriptor& out_mesh)
  {
    out_mesh.m_Bones = mesh.m_Bones;
    out_mesh.m_hDefaultSkeleton = mesh.m_hDefaultSkeleton;
    out_mesh.m_fMaxBoneVertexOffset = mesh.m_fMaxBoneVertexOffset;
  }
} // namespace

void plGoreMeshBuilder::BuildBody(const plGoreMeshData& mesh, const plGorePieceGeometry& body, BodyTriangles& out_triangles)
{
  const plGoreBody::Source& source = mesh.m_pBody->GetSource();
  const bool bFlip = mesh.m_pBody->IsWindingFlipped();
  const plUInt32 uiSubMeshes = mesh.m_SubMeshes.GetCount();

  out_triangles.m_SubMeshes = mesh.m_SubMeshes;
  for (auto& subMesh : out_triangles.m_SubMeshes)
    subMesh.m_uiPrimitiveCount = 0;
  for (plUInt32 uiTriangle : body.m_WholeTriangles)
    ++out_triangles.m_SubMeshes[source.m_SubMeshes[uiTriangle]].m_uiPrimitiveCount;

  plHybridArray<plUInt32, 16> next;
  plUInt32 uiFirst = 0;
  for (plUInt32 s = 0; s < uiSubMeshes; ++s)
  {
    next.PushBack(uiFirst);
    out_triangles.m_SubMeshes[s].m_uiFirstPrimitive = uiFirst;
    uiFirst += out_triangles.m_SubMeshes[s].m_uiPrimitiveCount;
  }

  out_triangles.m_Indices.SetCountUninitialized(uiFirst * 3);
  for (plUInt32 uiTriangle : body.m_WholeTriangles)
  {
    plUInt32* pTarget = &out_triangles.m_Indices[next[source.m_SubMeshes[uiTriangle]]++ * 3];
    const plUInt32* pSource = &source.m_Indices[uiTriangle * 3];

    pTarget[0] = pSource[0];
    pTarget[1] = pSource[bFlip ? 2 : 1];
    pTarget[2] = pSource[bFlip ? 1 : 2];
  }
}

bool plGoreMeshBuilder::BuildSkin(const plGoreMeshData& mesh, plArrayPtr<const plGoreVertex> vertices, const plGorePieceGeometry& body, plMeshResourceDescriptor& out_mesh)
{
  if (body.m_Skin.IsEmpty())
    return false;

  GoreMeshAssembler assembler(mesh, vertices);
  AddGoreSkin(mesh, body, false, assembler, out_mesh);
  if (assembler.IsEmpty())
    return false;

  assembler.WriteSkinVertices(out_mesh.MeshBufferDesc());
  assembler.WriteDeformation(out_mesh);
  CopyGoreSkinning(mesh, out_mesh);
  out_mesh.ComputeBounds();
  return true;
}

bool plGoreMeshBuilder::BuildFlesh(const plGoreMeshData& mesh, plArrayPtr<const plGoreVertex> vertices, const plGorePieceGeometry& body, plStringView sMaterial, plMeshResourceDescriptor& out_mesh)
{
  GoreMeshAssembler assembler(mesh, vertices);
  AddGoreFlesh(body, sMaterial, assembler, out_mesh);
  if (assembler.IsEmpty())
    return false;

  assembler.WriteFleshVertices(out_mesh.MeshBufferDesc());
  assembler.WriteDeformation(out_mesh);
  CopyGoreSkinning(mesh, out_mesh);
  out_mesh.ComputeBounds();
  return true;
}

bool plGoreMeshBuilder::BuildLooseSkin(const plGoreMeshData& mesh, plArrayPtr<const plGoreVertex> vertices, const plGorePieceGeometry& piece, const plGoreFrozenPose& pose, plMeshResourceDescriptor& out_mesh)
{
  GoreMeshAssembler assembler(mesh, vertices, &pose);
  AddGoreSkin(mesh, piece, true, assembler, out_mesh);
  if (assembler.IsEmpty())
    return false;

  assembler.WriteSkinVertices(out_mesh.MeshBufferDesc());
  out_mesh.ComputeBounds();
  return true;
}

bool plGoreMeshBuilder::BuildLooseFlesh(const plGoreMeshData& mesh, plArrayPtr<const plGoreVertex> vertices, const plGorePieceGeometry& piece, const plGoreFrozenPose& pose, plStringView sMaterial, plMeshResourceDescriptor& out_mesh)
{
  GoreMeshAssembler assembler(mesh, vertices, &pose);
  AddGoreFlesh(piece, sMaterial, assembler, out_mesh);
  if (assembler.IsEmpty())
    return false;

  assembler.WriteFleshVertices(out_mesh.MeshBufferDesc());
  out_mesh.ComputeBounds();
  return true;
}
