#include "dxso_analysis.h"

namespace dxvk {

  DxsoAnalyzer::DxsoAnalyzer(
    DxsoAnalysisInfo& analysis)
    : m_analysis(&analysis) { }

  void DxsoAnalyzer::processInstruction(
    const DxsoInstructionContext& ctx) {
    DxsoOpcode opcode = ctx.instruction.opcode;

    // Co-issued CNDs are issued before their parents,
    // except when the parent is a CND.
    if (opcode == DxsoOpcode::Cnd &&
        m_parentOpcode != DxsoOpcode::Cnd &&
        ctx.instruction.coissue) {
      m_analysis->coissues.push_back(ctx);
    }

    if (opcode == DxsoOpcode::TexKill)
      m_analysis->usesKill = true;

    auto markHighp = [&](const DxsoRegister& r) {
      if (r.id.type == DxsoRegisterType::Temp && r.id.num < 32)
        m_analysis->highpTempMask |= (1u << r.id.num);
    };

    // Track temp-to-temp data dependencies so highp requirements propagate
    // transitively backwards in finalize() (protects multi-hop UV, depth, and
    // weapon-refraction coordinate math from FP16 truncation).
    if (ctx.dst.id.type == DxsoRegisterType::Temp && ctx.dst.id.num < 32 &&
        opcode != DxsoOpcode::TexKill) {
      uint32_t deps = 0;
      for (uint32_t i = 0; i < 3; i++) {
        if (ctx.src[i].id.type == DxsoRegisterType::Temp && ctx.src[i].id.num < 32)
          deps |= (1u << ctx.src[i].id.num);
      }
      m_depMask[ctx.dst.id.num] |= deps;
    }

    // Any temp register used for texture coordinates, depth output, derivatives,
    // comparisons, texkill, transcendentals, or control-flow predicates stays FP32;
    // remaining fragment color/lighting temps qualify for Adreno 650 FP16.
    if (ctx.dst.id.type == DxsoRegisterType::DepthOut) {
      markHighp(ctx.src[0]);
      markHighp(ctx.src[1]);
      markHighp(ctx.src[2]);
    }
    switch (opcode) {
      case DxsoOpcode::TexKill:
        // SM2+/1.4 TexKill reads ctx.dst (not ctx.src[0]).
        markHighp(ctx.dst);
        break;
      case DxsoOpcode::Tex:
      case DxsoOpcode::TexCoord:
      case DxsoOpcode::TexBem:
      case DxsoOpcode::TexBemL:
      case DxsoOpcode::TexReg2Ar:
      case DxsoOpcode::TexReg2Gb:
      case DxsoOpcode::TexM3x2Pad:
      case DxsoOpcode::TexM3x2Tex:
      case DxsoOpcode::TexM3x3Pad:
      case DxsoOpcode::TexM3x3Tex:
      case DxsoOpcode::TexM3x3Spec:
      case DxsoOpcode::TexM3x3VSpec:
      case DxsoOpcode::TexReg2Rgb:
      case DxsoOpcode::TexDp3Tex:
      case DxsoOpcode::TexM3x2Depth:
      case DxsoOpcode::TexDp3:
      case DxsoOpcode::TexM3x3:
      case DxsoOpcode::TexDepth:
      case DxsoOpcode::DsX:
      case DxsoOpcode::DsY:
      case DxsoOpcode::If:
      case DxsoOpcode::Rep:
      case DxsoOpcode::Loop:
        markHighp(ctx.src[0]);
        break;
      case DxsoOpcode::TexLdl:
      case DxsoOpcode::Ifc:
      case DxsoOpcode::BreakC:
      case DxsoOpcode::Slt:
      case DxsoOpcode::Sge:
        markHighp(ctx.src[0]);
        markHighp(ctx.src[1]);
        break;
      case DxsoOpcode::TexLdd:
      case DxsoOpcode::Cmp:
      case DxsoOpcode::Cnd:
        markHighp(ctx.src[0]);
        markHighp(ctx.src[1]);
        markHighp(ctx.src[2]);
        break;
      case DxsoOpcode::Rcp:
      case DxsoOpcode::Rsq:
      case DxsoOpcode::Log:
      case DxsoOpcode::LogP:
      case DxsoOpcode::Exp:
      case DxsoOpcode::ExpP:
      case DxsoOpcode::SinCos:
        markHighp(ctx.src[0]);
        markHighp(ctx.dst);
        break;
      case DxsoOpcode::Pow:
        markHighp(ctx.src[0]);
        markHighp(ctx.src[1]);
        markHighp(ctx.dst);
        break;
      default:
        break;
    }

    if (opcode == DxsoOpcode::DsX
     || opcode == DxsoOpcode::DsY

     || opcode == DxsoOpcode::Tex
     || opcode == DxsoOpcode::TexCoord
     || opcode == DxsoOpcode::TexBem
     || opcode == DxsoOpcode::TexBemL
     || opcode == DxsoOpcode::TexReg2Ar
     || opcode == DxsoOpcode::TexReg2Gb
     || opcode == DxsoOpcode::TexM3x2Pad
     || opcode == DxsoOpcode::TexM3x2Tex
     || opcode == DxsoOpcode::TexM3x3Pad
     || opcode == DxsoOpcode::TexM3x3Tex
     || opcode == DxsoOpcode::TexM3x3Spec
     || opcode == DxsoOpcode::TexM3x3VSpec
     || opcode == DxsoOpcode::TexReg2Rgb
     || opcode == DxsoOpcode::TexDp3Tex
     || opcode == DxsoOpcode::TexM3x2Depth
     || opcode == DxsoOpcode::TexDp3
     || opcode == DxsoOpcode::TexM3x3
     //  Explicit LOD.
     //|| opcode == DxsoOpcode::TexLdd
     //|| opcode == DxsoOpcode::TexLdl
     || opcode == DxsoOpcode::TexDepth)
      m_analysis->usesDerivatives = true;

    m_parentOpcode = ctx.instruction.opcode;
  }

  void DxsoAnalyzer::finalize(size_t tokenCount) {
    m_analysis->bytecodeByteLength = tokenCount * sizeof(uint32_t);

    // Transitive backward propagation of FP32 precision across temp dependencies.
    uint32_t mask = m_analysis->highpTempMask;
    for (uint32_t prev = 0; prev != mask; ) {
      prev = mask;
      for (uint32_t d = 0; d < 32; d++) {
        if (mask & (1u << d))
          mask |= m_depMask[d];
      }
    }
    m_analysis->highpTempMask = mask;
  }

}