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

    // Any temp register used for texture coordinates, depth output, derivatives,
    // transcendentals, or control-flow predicates stays FP32; remaining fragment temps
    // safely qualify for Adreno 650 2x-throughput FP16 (RelaxedPrecision).
    if (ctx.dst.id.type == DxsoRegisterType::DepthOut) {
      markHighp(ctx.src[0]);
      markHighp(ctx.src[1]);
      markHighp(ctx.src[2]);
    }
    switch (opcode) {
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
      case DxsoOpcode::TexKill:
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
        markHighp(ctx.src[0]);
        markHighp(ctx.src[1]);
        break;
      case DxsoOpcode::TexLdd:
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
  }

}