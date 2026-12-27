#pragma once

#include <GorePlugin/Kernel/GoreHoleSolver.h>

/// The triangles of the body or of one loose piece.
struct plGorePieceGeometry
{
  plDynamicArray<plUInt32> m_WholeTriangles; ///< source triangles that are drawn unchanged, ascending
  plDynamicArray<plGoreTriangle> m_Skin;     ///< cut triangles with the mesh's own materials
  plDynamicArray<plGoreTriangle> m_Flesh;    ///< everything drawn with the flesh material

  bool IsEmpty() const { return m_WholeTriangles.IsEmpty() && m_Skin.IsEmpty() && m_Flesh.IsEmpty(); }
};

/// \brief Everything that happened to one mesh of a character, and what it looks like now.
struct plGoreMeshJob
{
  plSharedPtr<const plGoreBody> m_pBody;

  // state, in the mesh's bind pose
  plDynamicArray<plGoreShape> m_Shapes;
  plDynamicArray<plGorePaint> m_Paints;
  plDynamicArray<plGoreCut> m_Cuts; ///< a cut comes after the ones nearer to the torso, see plGoreMeshSolver::SortCuts

  /// Solved holes. Kept between jobs so only holes near a new hit are solved again.
  plDynamicArray<plGoreHoleGroupPtr> m_Holes;

  // result
  plDynamicArray<plGoreVertex> m_Vertices;
  plGorePieceGeometry m_Body;
  plDynamicArray<plGorePieceGeometry> m_Pieces; ///< parallel to the wanted cuts
};

/// \brief Turns a mesh and a list of wounds into the geometry of the body and its loose pieces.
class PL_GOREPLUGIN_DLL plGoreMeshSolver
{
public:
  /// Width of the blood-soaked band at a stump.
  static constexpr float s_fStumpBand = 0.03f;

  /// How far painted wounds and soaked bands lie above the skin.
  static constexpr float s_fShellOffset = 0.0006f;

  /// \param wantedCuts indices into job.m_Cuts of the pieces to build as well
  static void Solve(plGoreMeshJob& ref_job, plArrayPtr<const plUInt32> wantedCuts);

  /// Puts cuts nearer to the torso first.
  static void SortCuts(plDynamicArray<plGoreCut>& ref_cuts);
};
