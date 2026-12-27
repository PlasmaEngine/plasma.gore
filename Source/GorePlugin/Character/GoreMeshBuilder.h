#pragma once

#include <GorePlugin/Character/GoreCharacterData.h>
#include <GorePlugin/Kernel/GoreMeshSolver.h>

/// \brief The pose a loose piece is frozen in when it comes off.
struct plGoreFrozenPose
{
  plArrayPtr<const plMat4> m_Bones;       ///< one per bone of the mesh, from its bind pose into the space of the piece
  plArrayPtr<const float> m_MorphWeights; ///< one per morph channel of the mesh, or empty
};

/// \brief Turns the triangles of the cutter into mesh data for the renderer. Runs on worker threads.
struct PL_GOREPLUGIN_DLL plGoreMeshBuilder
{
  /// The triangles the body still draws from the vertices of the asset. Has every sub-mesh of the asset, also empty ones.
  struct BodyTriangles
  {
    plDynamicArray<plUInt32> m_Indices;
    plDynamicArray<plMeshResourceDescriptor::SubMesh> m_SubMeshes;
  };

  static void BuildBody(const plGoreMeshData& mesh, const plGorePieceGeometry& body, BodyTriangles& out_triangles);

  /// The body's skin around cuts, with the materials of the asset. Returns false when there is none.
  static bool BuildSkin(const plGoreMeshData& mesh, plArrayPtr<const plGoreVertex> vertices, const plGorePieceGeometry& body, plMeshResourceDescriptor& out_mesh);

  /// What is seen inside the body, and the wounds painted on it. Drawn with one flesh material. Returns false when there is none.
  static bool BuildFlesh(const plGoreMeshData& mesh, plArrayPtr<const plGoreVertex> vertices, const plGorePieceGeometry& body, plStringView sMaterial, plMeshResourceDescriptor& out_mesh);

  /// All skin of a loose piece, not skinned any more.
  static bool BuildLooseSkin(const plGoreMeshData& mesh, plArrayPtr<const plGoreVertex> vertices, const plGorePieceGeometry& piece, const plGoreFrozenPose& pose, plMeshResourceDescriptor& out_mesh);
  static bool BuildLooseFlesh(const plGoreMeshData& mesh, plArrayPtr<const plGoreVertex> vertices, const plGorePieceGeometry& piece, const plGoreFrozenPose& pose, plStringView sMaterial, plMeshResourceDescriptor& out_mesh);
};
