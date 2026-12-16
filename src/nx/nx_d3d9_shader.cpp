// nx_d3d9_shader.cpp -- D3D9 shader-model 3 bytecode to GLSL ES 3.00.
//
// Adapted from riicchhaarrd/KisakBlack, branch web-port, src/gfx_gl/gl_shader.cpp
// (TranslateD3D9Shader and the attribute mapping), GPL-3.0 like this tree. That
// translator has been run against this engine's real shaders through WebGL2 --
// its comments record the bugs the maps exposed (relative addressing for bone
// matrices, texld flavours, dcl dimensions, ddx/ddy, alpha test) -- so the
// instruction semantics are kept as they are there. What changed for this
// backend:
//
//   * GLSL ES 3.00 only. The desktop #version 120 path is gone: this is a core
//     4.3 context, which accepts ES 3.00 and not 1.20.
//   * The web build's batching variants (lightmap and material texture arrays,
//     instanced matrices, the ?dumpenv disassembler, env-var switches) are gone.
//   * The vertex epilogue adds, after the existing D3D9 -> GL depth fix, D3D9's
//     half-pixel offset (nxHalfPixel) and the y flip nx_d3d9_null.cpp stores
//     every render target with -- see "Render targets" there.
//   * vPos is gl_FragCoord less half a pixel: D3D9 puts pixel centres on whole
//     coordinates, GL on halves.
//   * Vertex-shader samplers are named svN, not sN, so that a vertex and a
//     pixel shader both declaring s0 do not collide in one program -- they are
//     different D3D9 slots (D3DVERTEXTEXTURESAMPLER0 + N versus N).
//   * A destination the translator cannot name (oC1+, oDepth, an undeclared
//     output) writes to a local instead of to the rvalue vec4(0.0), which was a
//     compile error; oDepth reaches gl_FragDepth.
//   * Skipped opcodes are counted and reported instead of vanishing.
#include "nx_d3d9_shader.h"

#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

// --- DX9 bytecode constants (documented format) ---
enum {  // opcodes (token & 0xFFFF) -- D3DSIO_*
    OP_MOV = 1, OP_ADD = 2, OP_SUB = 3, OP_MAD = 4, OP_MUL = 5, OP_RCP = 6, OP_RSQ = 7,
    OP_DP3 = 8, OP_DP4 = 9, OP_MIN = 10, OP_MAX = 11, OP_SLT = 12, OP_SGE = 13,
    OP_EXP = 14, OP_LOG = 15, OP_LIT = 16, OP_DST = 17, OP_LRP = 18, OP_FRC = 19,
    OP_M4x4 = 20, OP_M4x3 = 21, OP_M3x4 = 22, OP_M3x3 = 23, OP_M3x2 = 24, OP_CRS = 33, OP_SGN = 34,
    OP_EXPP = 78, OP_LOGP = 79, OP_CND = 80, OP_BREAKP = 96,
    OP_CALL = 25, OP_CALLNZ = 26, OP_LOOP = 27, OP_RET = 28, OP_ENDLOOP = 29, OP_LABEL = 30,
    OP_POW = 32, OP_ABS = 35, OP_NRM = 36, OP_SINCOS = 37,
    OP_REP = 38, OP_ENDREP = 39, OP_IF = 40, OP_IFC = 41, OP_ELSE = 42, OP_ENDIF = 43,
    OP_BREAK = 44, OP_BREAKC = 45, OP_MOVA = 46, OP_DEFB = 47, OP_DEFI = 48,
    OP_TEXKILL = 65, OP_TEXLD = 66, OP_CMP = 88, OP_DP2ADD = 90, OP_SETP = 94,
    OP_DSX = 91, OP_DSY = 92, OP_TEXLDD = 93, OP_TEXLDL = 95,
    OP_DCL = 31, OP_DEF = 81, OP_COMMENT = 0xFFFE, OP_END = 0xFFFF,
};
enum {  // register types
    RT_TEMP = 0, RT_INPUT = 1, RT_CONST = 2, RT_TEXTURE = 3, RT_RASTOUT = 4,
    RT_ATTROUT = 5, RT_OUTPUT = 6, RT_COLOROUT = 8, RT_DEPTHOUT = 9, RT_SAMPLER = 10,
    RT_MISCTYPE = 17, RT_PREDICATE = 19,   // ps_3.0 vPos (reg 0 = pixel position) / vFace (reg 1)
};

struct Operand { int type, reg, swizzle, writemask, mod, dmod;
                 bool rel = false; int relComp = 0;     // c[a0.<relComp> + reg]
                 bool relLoop = false; };               // T5Jool: c[aL + reg], the loop counter

Operand decodeParam(DWORD t) {
    Operand o;
    o.reg       = (int)(t & 0x7FF);
    o.type      = (int)(((t >> 28) & 0x7) | ((t & 0x1800) >> 8));
    o.writemask = (int)((t >> 16) & 0xF);
    o.swizzle   = (int)((t >> 16) & 0xFF);
    o.mod       = (int)((t >> 24) & 0xF);   // source modifier (D3DSPSM_*)
    o.dmod      = (int)((t >> 20) & 0xF);   // dest modifier (_sat = bit 0)
    return o;
}

// Decode a parameter that may use RELATIVE ADDRESSING (bit 13): `c[a0.x + N]`, the
// skinned-mesh bone-matrix indexing pattern. In sm2.0+ the relative flag adds an
// EXTRA address token after the parameter; treating it as the next source operand
// reads bones from garbage registers. Returns tokens used.
int decodeParamRel(const DWORD *tok, Operand &o) {
    o = decodeParam(tok[0]);
    if (tok[0] & 0x2000) {                    // D3DSHADER_ADDRMODE_RELATIVE
        o.rel = true;
        Operand a = decodeParam(tok[1]);      // address token: a0 (or aL) + swizzle
        o.relComp = a.swizzle & 0x3;          // .x/.y/.z/.w of the address register
        o.relLoop = a.type == 15;             // D3DSPR_LOOP: aL, not a0
        return 2;
    }
    return 1;
}

const char *kComp = "xyzw";

std::string maskStr(int m) {  // dest write-mask, e.g. 0b0111 -> ".xyz"
    if (m == 0xF || m == 0) return "";
    std::string s = ".";
    for (int i = 0; i < 4; ++i) if (m & (1 << i)) s += kComp[i];
    return s;
}

std::string swizStr(int sw) {  // src swizzle as a 4-component selector, "" if identity
    if (sw == 0xE4) return "";  // .xyzw
    std::string s = ".";
    for (int i = 0; i < 4; ++i) s += kComp[(sw >> (i * 2)) & 0x3];
    return s;
}

struct Ctx {
    bool isPixel = false;
    const char *cArr() const { return isPixel ? "psc" : "vsc"; }
    std::map<int, std::pair<int,int>> inputs;   // reg -> (usage, usageIndex)
    std::map<int, std::pair<int,int>> outputs;  // reg -> (usage, usageIndex)  (vertex)
    std::set<int> samplers;
    std::map<int, int> samplerDim;   // sampler reg -> D3DSTT: 2=2D, 3=CUBE, 4=VOLUME
    std::map<int, float[4]> defs;
    bool usedRel = false;                       // c[a0 + N]: read through nxCRel, which knows the defs
    std::vector<std::pair<int,int>> aLRange;    // open LOOPs: lowest and highest aL (innermost last)
    std::map<int, int> idefs;                   // DEFI integer constant reg -> count (.x)
    std::map<int, std::pair<int,int>> idefLoop; // T5Jool: DEFI reg -> (start .y, step .z) for LOOP
    std::set<int> usedTemps;
    bool usedConst = false;
    bool usedA0    = false;   // MOVA / relative addressing: declare ivec4 a0
    bool usedPred  = false;   // setp / predicated instructions: vec4 p0 (1.0 true, 0.0 false)
    bool usedSink  = false;   // a destination with no GLSL name: write nxSink
    bool usedDepth = false;   // oDepth: nxDepth.x goes to gl_FragDepth
    int  maxConst  = -1;      // highest runtime-constant register referenced (sizes vsc[]/psc[])
    uint32_t constMask[8] = {};   // bit N: the shader reads register N (all of them under relative addressing)
    unsigned unknownOps = 0, firstUnknownOp = 0;
};

// D3DDECLUSAGE -> a stable varying name shared between the vs and ps stages.
std::string varyingName(int usage, int index) {
    static const char *u[] = {"POSITION","BLENDW","BLENDI","NORMAL","PSIZE","TEXCOORD",
                              "TANGENT","BINORMAL","TESSFACTOR","POSITIONT","COLOR","FOG",
                              "DEPTH","SAMPLE"};
    std::ostringstream s;
    s << "v_" << (usage >= 0 && usage < 14 ? u[usage] : "X") << index;
    return s.str();
}

std::string attribName(int usage, int index) {
    char buf[32];
    NX_ShaderAttribName(usage, index, buf, sizeof(buf));
    return buf;
}

std::string regName(Ctx &c, const Operand &o, bool isDest) {
    switch (o.type) {
        case RT_TEMP:    c.usedTemps.insert(o.reg); { std::ostringstream s; s << "r" << o.reg; return s.str(); }
        case RT_CONST:
            if (o.rel) {
                // c[a0.<comp> + N]: the runtime index can reach any register, so the
                // array must span all 256 (clamped -- OOB indexing is UB in GLSL).
                c.usedConst = true; c.maxConst = 255;
                for (uint32_t &m : c.constMask) m = ~0u;
                std::ostringstream s;
                if (o.relLoop) {
                    // T5Jool: c[aL + N] inside a loop -- the bloom streaks' and blurs' sixteen taps. This
                    // read a0 (never set in those shaders), so every tap read the same register.
                    // aL's range is known: only when a def constant lies in it does the read go through
                    // nxCRel's comparisons (full-screen blurs ran them on every tap of every pixel).
                    bool defInRange = c.aLRange.empty();
                    if (!defInRange)
                        for (auto &d : c.defs)
                            if (d.first >= c.aLRange.back().first + o.reg && d.first <= c.aLRange.back().second + o.reg)
                                defInRange = true;
                    if (!defInRange) {
                        s << c.cArr() << "[clamp(aL + " << o.reg << ", 0, 255)]";
                        return s.str();
                    }
                    s << "nxCRel(aL + " << o.reg << ")";
                } else {
                    c.usedA0 = true;
                    s << "nxCRel(a0." << kComp[o.relComp] << " + " << o.reg << ")";
                }
                c.usedRel = true;
                return s.str();
            }
            if (c.defs.count(o.reg)) { std::ostringstream s; s << "c" << o.reg << "_def"; return s.str(); }
            c.usedConst = true; if (o.reg > c.maxConst) c.maxConst = o.reg;
            if (o.reg >= 0 && o.reg < 256) c.constMask[o.reg >> 5] |= 1u << (o.reg & 31);
            { std::ostringstream s; s << c.cArr() << "[" << o.reg << "]"; return s.str(); }
        case RT_INPUT:
            if (c.isPixel) { auto it = c.inputs.find(o.reg);
                             return it != c.inputs.end() ? varyingName(it->second.first, it->second.second) : "vec4(0.0)"; }
            else { auto it = c.inputs.find(o.reg);
                   return it != c.inputs.end() ? attribName(it->second.first, it->second.second) : "aPos"; }
        case RT_OUTPUT: {
            auto it = c.outputs.find(o.reg);
            if (it != c.outputs.end()) {
                if (it->second.first == D3DDECLUSAGE_POSITION || it->second.first == D3DDECLUSAGE_POSITIONT)
                    return "gl_Position";
                return varyingName(it->second.first, it->second.second);
            }
            if (o.reg == 0) return "gl_Position";
            break;
        }
        case RT_RASTOUT:  return "gl_Position";
        case RT_COLOROUT:
            // Only render target 0 is bound here; a second colour written to the same
            // output would overwrite the first.
            if (o.reg == 0) return "fragColor";
            break;
        case RT_DEPTHOUT: c.usedDepth = true; return "nxDepth";
        case RT_SAMPLER:  { std::ostringstream s; s << (c.isPixel ? "s" : "sv") << o.reg; return s.str(); }
        case RT_PREDICATE: c.usedPred = true; return "p0";
        case RT_MISCTYPE: // vPos (pixel position) / vFace (front-facing)
            return o.reg == 1 ? "vec4(gl_FrontFacing ? 1.0 : -1.0)"
                              : "(gl_FragCoord - vec4(0.5, 0.5, 0.0, 0.0))";
        default: break;
    }
    if (isDest) { c.usedSink = true; return "nxSink"; }
    return "vec4(0.0)";
}

// Apply a D3DSPSM_* source modifier (bias/sign/x2 etc. expand packed normals).
std::string applyMod(const std::string &e, int mod) {
    switch (mod) {
        case 1:  return "(-" + e + ")";                 // negate
        case 2:  return "(" + e + " - 0.5)";            // bias
        case 3:  return "(-(" + e + " - 0.5))";         // bias-negate
        case 4:  return "(2.0*(" + e + ") - 1.0)";      // sign / _bx2
        case 5:  return "(-(2.0*(" + e + ") - 1.0))";   // _bx2 negate
        case 6:  return "(1.0 - " + e + ")";            // complement
        case 7:  return "(2.0*(" + e + "))";            // _x2
        case 8:  return "(-2.0*(" + e + "))";           // _x2 negate
        case 11: return "abs(" + e + ")";               // abs
        case 12: return "(-abs(" + e + "))";            // abs-negate
        default: return e;                              // none / unsupported (dz,dw,not)
    }
}

// T5Jool: D3D9 shader arithmetic treats 0 * x as 0 whatever x is, inf and NaN included, and shaders rely on
// it: a 1/0 that a zero weight should cancel turns into NaN otherwise, and a blur spreads it (bloom, depth of
// field, the pause blur). DXVK emulates the rule (d3d9.floatEmulation); so do these, for mul, mad and the dot
// products. Off by default, as the DXVK path runs it (d3d9.floatEmulation=False in its config) with no visible
// difference, and the emulation turns every multiply into a handful of instructions; T5_D3D9_FLOAT=1 turns it on.
static bool nxFloatEmu()
{
    static const bool on = [] { const char *e = getenv("T5_D3D9_FLOAT"); return e && e[0] == '1'; }();
    return on;
}
static const char *kFloatFns =
    "vec4 nxMul(vec4 a, vec4 b) {\n"
    "    return mix(a * b, vec4(0.0), bvec4(vec4(equal(a, vec4(0.0))) + vec4(equal(b, vec4(0.0)))));\n"
    "}\n"
    "float nxDot2(vec4 a, vec4 b) { vec4 p = nxMul(a, b); return p.x + p.y; }\n"
    "float nxDot3(vec4 a, vec4 b) { vec4 p = nxMul(a, b); return p.x + p.y + p.z; }\n"
    "float nxDot4(vec4 a, vec4 b) { vec4 p = nxMul(a, b); return p.x + p.y + p.z + p.w; }\n";

std::string srcExpr(Ctx &c, const Operand &o) {
    return applyMod(regName(c, o, false) + swizStr(o.swizzle), o.mod);
}

// Emit one instruction as `dst<mask> = (<expr>)<mask>;`.
void emitInstr(Ctx &c, int op, const Operand *src, int nsrc, const Operand &dst,
               std::ostringstream &body, const std::string &ind, int ctrl = 0, const Operand *pred = nullptr) {
    auto s = [&](int i) { return srcExpr(c, src[i]); };
    // TEXKILL discards the fragment when any of the tested register's xyz < 0; it has
    // no destination, so handle it before the dst<mask>= path below.
    if (op == OP_TEXKILL) {
        body << ind << "if (any(lessThan((" << regName(c, dst, false) << ").xyz, vec3(0.0)))) discard;\n";
        return;
    }
    // MOVA loads the address register a0 (round-to-nearest per D3D9 spec); a0 then
    // drives relative constant addressing (bone-matrix indexing in skinned meshes).
    if (op == OP_MOVA) {
        c.usedA0 = true;
        std::string m = maskStr(dst.writemask);
        body << ind << "a0" << m << " = ivec4(floor(" << s(0) << " + 0.5))" << m << ";\n";
        return;
    }
    std::string expr;
    switch (op) {
        case OP_MOV:   expr = s(0); break;
        case OP_ADD:   expr = s(0) + " + " + s(1); break;
        case OP_SUB:   expr = s(0) + " - " + s(1); break;
        // T5Jool: D3D9's 0 * anything = 0 (nxMul, see kFloatFns) unless T5_D3D9_FLOAT=0.
        case OP_MUL:   expr = nxFloatEmu() ? "nxMul(" + s(0) + ", " + s(1) + ")" : s(0) + " * " + s(1); break;
        case OP_MAD:   expr = nxFloatEmu() ? "nxMul(" + s(0) + ", " + s(1) + ") + " + s(2)
                                           : s(0) + " * " + s(1) + " + " + s(2); break;
        case OP_LRP:   expr = "mix(" + s(2) + ", " + s(1) + ", " + s(0) + ")"; break;  // dst = src2 + src0*(src1-src2)
        case OP_MIN:   expr = "min(" + s(0) + ", " + s(1) + ")"; break;
        case OP_MAX:   expr = "max(" + s(0) + ", " + s(1) + ")"; break;
        case OP_FRC:   expr = "fract(" + s(0) + ")"; break;
        case OP_ABS:   expr = "abs(" + s(0) + ")"; break;
        case OP_SLT:   expr = "vec4(lessThan(" + s(0) + ", " + s(1) + "))"; break;
        case OP_SGE:   expr = "vec4(greaterThanEqual(" + s(0) + ", " + s(1) + "))"; break;
        // src0>=0 ? src1 : src2, chosen and not blended: a float mix turned an inf in the unchosen operand into NaN.
        case OP_CMP:   expr = "mix(" + s(2) + ", " + s(1) + ", greaterThanEqual(" + s(0) + ", vec4(0.0)))"; break;
        // rcp, rsq and nrm stay finite, as in DXVK (and D3D9 drivers): 1/0 is FLT_MAX, not inf. An inf here
        // reached vertex positions through a 0 * inf (rain stretched by a zero velocity) and drew streaks across
        // the screen to the horizon in Cuba; with FLT_MAX the 0 * FLT_MAX is 0 and the particle stays put.
        case OP_RCP:   expr = "vec4(clamp(1.0 / (" + s(0) + ").x, -3.4028235e38, 3.4028235e38))"; break;
        case OP_RSQ:   expr = "vec4(min(inversesqrt(abs((" + s(0) + ").x)), 3.4028235e38))"; break;   // D3D9: 1/sqrt(|x|)
        case OP_EXP:   expr = "vec4(exp2((" + s(0) + ").x))"; break;
        case OP_LOG:   expr = "vec4(log2(abs((" + s(0) + ").x)))"; break;
        case OP_POW:   expr = "vec4(pow(abs((" + s(0) + ").x), (" + s(1) + ").x))"; break;
        case OP_NRM:   expr = "vec4((" + s(0) + ").xyz * min(inversesqrt(dot((" + s(0) + ").xyz, (" + s(0) + ").xyz)), 3.4028235e38), 0.0)"; break;
        case OP_SINCOS:expr = "vec4(cos((" + s(0) + ").x), sin((" + s(0) + ").x), 0.0, 0.0)"; break;
        case OP_DP3:   expr = nxFloatEmu() ? "vec4(nxDot3(" + s(0) + ", " + s(1) + "))"
                                           : "vec4(dot((" + s(0) + ").xyz, (" + s(1) + ").xyz))"; break;
        case OP_DP4:   expr = nxFloatEmu() ? "vec4(nxDot4(" + s(0) + ", " + s(1) + "))"
                                           : "vec4(dot(" + s(0) + ", " + s(1) + "))"; break;
        case OP_DP2ADD:expr = nxFloatEmu() ? "vec4(nxDot2(" + s(0) + ", " + s(1) + ") + (" + s(2) + ").x)"
                                           : "vec4(dot((" + s(0) + ").xy, (" + s(1) + ").xy) + (" + s(2) + ").x)"; break;
        // Screen-space partial derivatives (mip selection, distance detail).
        case OP_DSX:   expr = "dFdx(" + s(0) + ")"; break;
        case OP_DSY:   expr = "dFdy(" + s(0) + ")"; break;
        case OP_TEXLD: {
            // The instruction-token control bits select the texld flavour:
            // 1 = texldp (projective divide), 2 = texldb (bias in .w).
            std::string samp = regName(c, src[1], false);
            int sreg = src[1].reg;
            int dim = c.samplerDim.count(sreg) ? c.samplerDim.at(sreg) : 2;
            if (ctrl == 1 && dim == 2) {
                expr = "textureProj(" + samp + ", " + s(0) + ")";
                // T5Jool: a depth texture here is a D3D9 hardware shadow map, which returns the depth
                // comparison, not the depth (see nxShadow).
                if (c.isPixel)
                    expr = "((nxShadowMask & " + std::to_string(1 << (sreg & 15)) + ") != 0 ? nxShadow(" + samp +
                           ", (" + s(0) + ").xyz / (" + s(0) + ").w) : " + expr + ")";
            } else {
                // Coordinate arity follows the sampler's declared dimension: cube and
                // volume lookups take .xyz.
                const char *coords = (dim == 3 || dim == 4) ? ".xyz" : ".xy";
                if (ctrl == 2 && c.isPixel)
                    expr = "texture(" + samp + ", (" + s(0) + ")" + coords + ", (" + s(0) + ").w)";
                else
                    expr = "texture(" + samp + ", (" + s(0) + ")" + coords + ")";
                if (c.isPixel && dim == 2)
                    expr = "((nxShadowMask & " + std::to_string(1 << (sreg & 15)) + ") != 0 ? nxShadow(" + samp +
                           ", (" + s(0) + ").xyz) : " + expr + ")";
            }
            break;
        }
        case OP_TEXLDL: {
            // Explicit-LOD sample: the LOD rides in coord .w (CoD blurs reflections by
            // gloss through it).
            int sreg2 = src[1].reg;
            int dim = c.samplerDim.count(sreg2) ? c.samplerDim.at(sreg2) : 2;
            const char *coords = (dim == 3 || dim == 4) ? ".xyz" : ".xy";
            expr = "textureLod(" + regName(c, src[1], false) + ", (" + s(0) + ")" + coords + ", (" + s(0) + ").w)";
            // T5Jool: the sun shadow's four PCF taps are texldl (in branches, so no derivatives). On a depth texture
            // that is a hardware shadow map too: compared, and filtered. Sampled as plain depth they were not filtered,
            // and the shadow edges came out in blocks.
            if (c.isPixel && dim == 2)
                expr = "((nxShadowMask & " + std::to_string(1 << (sreg2 & 15)) + ") != 0 ? nxShadowLod(" +
                       regName(c, src[1], false) + ", (" + s(0) + ").xyz) : " + expr + ")";
            break;
        }
        case OP_TEXLDD: {
            // Explicit-gradient sample (ddx/ddy in src[2]/src[3]).
            int sreg2 = src[1].reg;
            int dim = c.samplerDim.count(sreg2) ? c.samplerDim.at(sreg2) : 2;
            const char *coords = (dim == 3 || dim == 4) ? ".xyz" : ".xy";
            if (nsrc >= 4)
                expr = "textureGrad(" + regName(c, src[1], false) + ", (" + s(0) + ")" + coords +
                       ", (" + srcExpr(c, src[2]) + ")" + coords + ", (" + srcExpr(c, src[3]) + ")" + coords + ")";
            else
                expr = "texture(" + regName(c, src[1], false) + ", (" + s(0) + ")" + coords + ")";
            break;
        }
        // Matrix multiplies: rows are the source register and the ones after it.
        case OP_M4x4: case OP_M4x3: case OP_M3x4: case OP_M3x3: case OP_M3x2: {
            const int rows = op == OP_M4x4 || op == OP_M3x4 ? 4 : op == OP_M3x2 ? 2 : 3;
            const bool three = op != OP_M4x4 && op != OP_M4x3;
            expr = "vec4(";
            for (int i = 0; i < 4; ++i) {
                if (i) expr += ", ";
                if (i >= rows) { expr += "0.0"; continue; }
                Operand row = src[1];
                row.reg += i;
                expr += three ? "dot((" + s(0) + ").xyz, (" + srcExpr(c, row) + ").xyz)"
                              : "dot(" + s(0) + ", " + srcExpr(c, row) + ")";
            }
            expr += ")";
            break;
        }
        case OP_CRS:   expr = "vec4(cross((" + s(0) + ").xyz, (" + s(1) + ").xyz), 0.0)"; break;
        case OP_SGN:   expr = "sign(" + s(0) + ")"; break;
        case OP_DST:   expr = "vec4(1.0, (" + s(0) + ").y * (" + s(1) + ").y, (" + s(0) + ").z, (" + s(1) + ").w)"; break;
        case OP_LIT:   expr = "vec4(1.0, max((" + s(0) + ").x, 0.0), (" + s(0) + ").x > 0.0 ? pow(max((" + s(0) +
                              ").y, 0.0), clamp((" + s(0) + ").w, -127.9961, 127.9961)) : 0.0, 1.0)"; break;
        case OP_EXPP:  expr = "vec4(exp2((" + s(0) + ").x))"; break;
        case OP_LOGP:  expr = "vec4(log2(abs((" + s(0) + ").x)))"; break;
        case OP_CND:   expr = "mix(" + s(2) + ", " + s(1) + ", greaterThan(" + s(0) + ", vec4(0.5)))"; break;
        // setp_<cmp>: the predicate register, per component.
        case OP_SETP: {
            static const char *fn[7] = { "greaterThan", "greaterThan", "equal", "greaterThanEqual",
                                         "lessThan", "notEqual", "lessThanEqual" };
            expr = std::string("vec4(") + fn[(ctrl >= 1 && ctrl <= 6) ? ctrl : 0] + "(" + s(0) + ", " + s(1) + "))";
            break;
        }
        default:
            if (!c.unknownOps++) c.firstUnknownOp = (unsigned)op;
            return;
    }
    std::string dn = regName(c, dst, true);
    std::string m  = maskStr(dst.writemask);
    if (dst.dmod & 1) expr = "clamp(" + expr + ", 0.0, 1.0)";   // _sat: clamp result to [0,1]
    if (pred) {
        // (p0) / (!p0) instr: only the components whose predicate is set are written.
        std::string p = "p0" + swizStr(pred->swizzle);
        if (pred->mod == 13) p = "(1.0 - " + p + ")";   // D3DSPSM_NOT
        c.usedPred = true;
        body << ind << dn << m << " = mix(" << dn << ", (" << expr << "), greaterThan(" << p << ", vec4(0.5)))" << m << ";\n";
        return;
    }
    body << ind << dn << m << " = (" << expr << ")" << m << ";\n";
}

} // namespace

// ---- Canonical vertex-attribute mapping -----------------------------------
//
// One generic attribute location per (usage, usageIndex), laid out to fit the 16
// locations GL guarantees.
int NX_ShaderAttribLocation(int usage, int usageIndex) {
    switch (usage) {
        case D3DDECLUSAGE_POSITION:
        case D3DDECLUSAGE_POSITIONT:   return usageIndex == 0 ? 0 : -1;
        case D3DDECLUSAGE_BLENDWEIGHT: return usageIndex == 0 ? 1 : -1;
        case D3DDECLUSAGE_BLENDINDICES:return usageIndex == 0 ? 2 : -1;
        case D3DDECLUSAGE_NORMAL:      return usageIndex == 0 ? 3 : -1;
        case D3DDECLUSAGE_TANGENT:     return usageIndex == 0 ? 4 : -1;
        case D3DDECLUSAGE_COLOR:       return usageIndex <= 1 ? 5 + usageIndex : -1;   // COLOR0..1  -> 5,6
        case D3DDECLUSAGE_TEXCOORD:    return usageIndex <= 8 ? 7 + usageIndex : -1;   // TEXCOORD0..8 -> 7..15
        default:                       return -1;
    }
}

void NX_ShaderAttribName(int usage, int usageIndex, char *buf, unsigned size) {
    switch (usage) {
        case D3DDECLUSAGE_POSITION:
        case D3DDECLUSAGE_POSITIONT:    snprintf(buf, size, "aPos"); return;
        case D3DDECLUSAGE_BLENDWEIGHT:  snprintf(buf, size, "aBlendWeight"); return;
        case D3DDECLUSAGE_BLENDINDICES: snprintf(buf, size, "aBlendIndices"); return;
        case D3DDECLUSAGE_NORMAL:       snprintf(buf, size, "aNormal"); return;
        case D3DDECLUSAGE_TANGENT:      snprintf(buf, size, "aTangent"); return;
        case D3DDECLUSAGE_COLOR:        snprintf(buf, size, "aColor%d", usageIndex); return;
        case D3DDECLUSAGE_TEXCOORD:     snprintf(buf, size, "aTexCoord%d", usageIndex); return;
        default:                        snprintf(buf, size, "aUsage%d_%d", usage, usageIndex); return;
    }
}

int NX_ShaderAttribAll(int (*pairs)[2], int max) {
    static const int kUsages[] = { D3DDECLUSAGE_POSITION, D3DDECLUSAGE_BLENDWEIGHT,
                                   D3DDECLUSAGE_BLENDINDICES, D3DDECLUSAGE_NORMAL,
                                   D3DDECLUSAGE_TANGENT, D3DDECLUSAGE_COLOR,
                                   D3DDECLUSAGE_TEXCOORD };
    int n = 0;
    for (int u : kUsages) {
        int maxIdx = (u == D3DDECLUSAGE_TEXCOORD) ? 8 : (u == D3DDECLUSAGE_COLOR ? 1 : 0);
        for (int i = 0; i <= maxIdx && n < max; ++i) {
            pairs[n][0] = u;
            pairs[n][1] = i;
            ++n;
        }
    }
    return n;
}

// T5Jool: where a varying lives for the native Vulkan renderer, which matches the stages by location and not by
// name: the sixteen texture coordinates first (the world shaders use TEXCOORD8 and 9), then the colours, then the
// rest; 24 locations, inside the 32 that Adreno and Mali take.
static int nxVaryingLocation(int usage, int index)
{
    switch (usage) {
    case D3DDECLUSAGE_TEXCOORD: return index < 16 ? index : 23;
    case D3DDECLUSAGE_COLOR:    return index < 2 ? 16 + index : 23;
    case D3DDECLUSAGE_NORMAL:   return 18;
    case D3DDECLUSAGE_TANGENT:  return 19;
    case D3DDECLUSAGE_BINORMAL: return 20;
    case D3DDECLUSAGE_FOG:      return 21;
    case D3DDECLUSAGE_POSITION: return 22;
    default:                    return 23;
    }
}

static char *nxTranslate(const DWORD *tok, NxShaderInfo *info, bool vk);

char *NX_TranslateD3D9Shader(const DWORD *tok, NxShaderInfo *info) { return nxTranslate(tok, info, false); }
char *NX_TranslateD3D9ShaderVk(const DWORD *tok, NxShaderInfo *info) { return nxTranslate(tok, info, true); }

static char *nxTranslate(const DWORD *tok, NxShaderInfo *info, bool vk)
{
    if (!tok)
        return nullptr;
    Ctx c;
    DWORD ver = *tok++;
    if ((ver >> 16) != 0xFFFF && (ver >> 16) != 0xFFFE)
        return nullptr;   // not a shader token stream
    c.isPixel = (ver >> 16) == 0xFFFF;

    std::ostringstream body;
    int indent = 1, loopId = 0;
    auto ind = [](int n) { return std::string(2 * (n < 1 ? 1 : n), ' '); };
    // D3DSHADER_COMPARISON (ctrl): 1 GT, 2 EQ, 3 GE, 4 LT, 5 NE, 6 LE.
    auto cmpStr = [&](int cc, const Operand &a, const Operand &b) {
        static const char *ops[] = { ">", ">", "==", ">=", "<", "!=", "<=" };
        const char *o = (cc >= 1 && cc <= 6) ? ops[cc] : ">";
        return "(" + srcExpr(c, a) + ").x " + o + " (" + srcExpr(c, b) + ").x";
    };
    const DWORD *start = tok;
    for (;;) {
        if (tok - start > (1 << 16))
            return nullptr;   // runaway: no END token
        DWORD t = *tok++;
        int op = (int)(t & 0xFFFF);
        if (op == OP_END) break;
        if (op == OP_COMMENT) { tok += (t >> 16) & 0x7FFF; continue; }
        int len  = (int)((t >> 24) & 0xF);
        int ctrl = (int)((t >> 16) & 0xFF);   // comparison field for IFC/BREAKC

        if (op == OP_DCL) {
            DWORD usageTok = *tok;
            Operand reg = decodeParam(tok[1]);
            tok += len;
            if (reg.type == RT_SAMPLER) {
                c.samplers.insert(reg.reg);
                // dcl_2d/dcl_cube/dcl_volume: texture type in usage token bits 27..30.
                // Typing every sampler sampler2D breaks the volume and cube lookups.
                c.samplerDim[reg.reg] = (int)((usageTok >> 27) & 0xF);
            }
            else {
                int usage = (int)(usageTok & 0x1F);
                int index = (int)((usageTok >> 16) & 0xF);
                if (reg.type == RT_INPUT)       c.inputs[reg.reg]  = {usage, index};
                else if (reg.type == RT_OUTPUT) c.outputs[reg.reg] = {usage, index};
            }
            continue;
        }
        if (op == OP_DEF) {
            Operand reg = decodeParam(tok[0]);
            float f[4]; std::memcpy(f, &tok[1], sizeof(f));
            std::memcpy(c.defs[reg.reg], f, sizeof(f));
            tok += len; continue;
        }
        if (op == OP_DEFI) { Operand reg = decodeParam(tok[0]); c.idefs[reg.reg] = (int)tok[1];
                             c.idefLoop[reg.reg] = std::make_pair((int)tok[2], (int)tok[3]); tok += len; continue; }
        if (op == OP_DEFB || op == OP_LABEL || op == OP_CALL || op == OP_CALLNZ ||
            op == OP_RET) {
            if (op != OP_DEFB && !c.unknownOps++) c.firstUnknownOp = (unsigned)op;
            tok += len; continue;
        }

        // Structured control flow. (Dropping IF/ELSE/ENDIF would run both branches.)
        if (op == OP_ELSE)    { if (indent > 1) --indent; body << ind(indent) << "} else {\n"; ++indent; tok += len; continue; }
        if (op == OP_ENDIF || op == OP_ENDREP || op == OP_ENDLOOP) { if (op == OP_ENDLOOP && !c.aLRange.empty()) c.aLRange.pop_back();
                                                                     if (indent > 1) --indent; body << ind(indent) << "}\n"; tok += len; continue; }
        if (op == OP_BREAKP)  { Operand a = decodeParam(tok[0]); c.usedPred = true;
                                std::string p = "(p0" + swizStr(a.swizzle) + ").x";
                                if (a.mod == 13) p = "1.0 - " + p;
                                body << ind(indent) << "if (" << p << " > 0.5) break;\n"; tok += len; continue; }
        if (op == OP_BREAK)   { body << ind(indent) << "break;\n"; tok += len; continue; }
        if (op == OP_IF)      { Operand a = decodeParam(tok[0]); body << ind(indent) << "if (bool((" << srcExpr(c, a) << ").x)) {\n"; ++indent; tok += len; continue; }
        if (op == OP_IFC)     { Operand a = decodeParam(tok[0]), b = decodeParam(tok[1]); body << ind(indent) << "if (" << cmpStr(ctrl, a, b) << ") {\n"; ++indent; tok += len; continue; }
        if (op == OP_BREAKC)  { Operand a = decodeParam(tok[0]), b = decodeParam(tok[1]); body << ind(indent) << "if (" << cmpStr(ctrl, a, b) << ") break;\n"; tok += len; continue; }
        if (op == OP_REP || op == OP_LOOP) {
            // LOOP's operands are aL then i#; REP's only i#. i# is (count, start, step): aL runs from
            // start by step, and c[aL + N] reads through it.
            Operand cnt = decodeParam(tok[op == OP_LOOP && len >= 2 ? 1 : 0]);
            int n = 4; auto di = c.idefs.find(cnt.reg); if (di != c.idefs.end() && di->second > 0) n = di->second;
            int start = 0, step = 1;
            auto li = c.idefLoop.find(cnt.reg);
            if (li != c.idefLoop.end()) { start = li->second.first; step = li->second.second; }
            int id = loopId++;
            body << ind(indent) << "for (int aL" << id << " = 0; aL" << id << " < " << n << "; ++aL" << id << ") {\n";
            ++indent;
            if (op == OP_LOOP) {
                body << ind(indent) << "int aL = " << start << " + aL" << id << " * " << step << ";\n";
                const int last = start + (n - 1) * step;
                c.aLRange.push_back(std::make_pair(std::min(start, last), std::max(start, last)));
            }
            tok += len; continue;
        }

        // Arithmetic / sample: dst then sources, decoded sequentially -- a parameter
        // with the relative-addressing bit consumes an extra address token.
        Operand dst;
        int k = decodeParamRel(tok, dst);
        // A predicated instruction (D3DSHADER_INSTRUCTION_PREDICATED) carries the predicate token right after
        // its destination; read as a source it shifted every operand by one.
        const bool predicated = (t & 0x10000000u) != 0;
        Operand predOp;
        if (predicated && k < len)
            predOp = decodeParam(tok[k++]);
        Operand src[4];                      // texldd carries 4 sources (coords, sampler, ddx, ddy)
        int nsrc = 0;
        while (k < len && nsrc < 4) k += decodeParamRel(tok + k, src[nsrc++]);
        tok += len;
        emitInstr(c, op, src, nsrc, dst, body, ind(indent), ctrl, predicated ? &predOp : nullptr);
    }

    std::ostringstream o;
    auto samplerType = [&](int sN) {
        int dim = c.samplerDim.count(sN) ? c.samplerDim.at(sN) : 2;
        return dim == 4 ? "sampler3D" : dim == 3 ? "samplerCube" : "sampler2D";
    };
    // The pixel shader's helper for D3D9 hardware shadow maps (see below), the same in both dialects.
    static const char *kShadowFn =
             "vec4 nxShadow(sampler2D s, vec3 p) {\n"
             "    vec2 ts = vec2(textureSize(s, 0));\n"
             "    vec2 f = p.xy * ts - 0.5;\n"
             "    vec2 i = floor(f);\n"
             "    vec2 w = f - i;\n"
             "    vec2 uv = (i + 0.5) / ts;\n"
             "    vec2 d = 1.0 / ts;\n"
             "    float a = step(p.z, texture(s, uv).r);\n"
             "    float b = step(p.z, texture(s, uv + vec2(d.x, 0.0)).r);\n"
             "    float c = step(p.z, texture(s, uv + vec2(0.0, d.y)).r);\n"
             "    float e = step(p.z, texture(s, uv + d).r);\n"
             "    return vec4(mix(mix(a, b, w.x), mix(c, e, w.x), w.y));\n"
             "}\n";
    if (vk) {
        // T5Jool: the native Vulkan renderer (nx_d3d9_vk.cpp). GLSL 4.50 for glslang: every input, output and
        // resource at an explicit place. Set 0 holds the two constant files, set 1 the samplers (the pixel
        // shader's sN at binding N, the vertex shader's svN at 16 + N), and the per-draw values the OpenGL ES
        // dialect keeps in uniforms are push constants, in the same block for both stages.
        o << "#version 450\n";
        o << "layout(push_constant) uniform NxPush { vec2 nxHalfPixel; int uAlphaTestFunc; float uAlphaRef;"
             " int nxShadowMask; int nxClampOut; } nxPc;\n";
        o << "#define nxHalfPixel nxPc.nxHalfPixel\n#define uAlphaTestFunc nxPc.uAlphaTestFunc\n"
             "#define uAlphaRef nxPc.uAlphaRef\n#define nxShadowMask nxPc.nxShadowMask\n"
             "#define nxClampOut nxPc.nxClampOut\n";
        if (c.isPixel) {
            for (auto &in : c.inputs)
                o << "layout(location = " << nxVaryingLocation(in.second.first, in.second.second) << ") in vec4 "
                  << varyingName(in.second.first, in.second.second) << ";\n";
            // Image and sampler apart (the image at binding N, its sampler at 32 + N, as the device writes them),
            // so a depth texture can also be read through the comparison sampler at binding 64: the hardware's
            // filtered compare, D3D9's own shadow-map lookup, one fetch instead of nxShadow's four.
            o << "layout(set = 1, binding = 64) uniform samplerShadow nxCmp;\n";
            for (int sN : c.samplers) {
                const char *t = samplerType(sN);
                const char *img = !strcmp(t, "sampler3D") ? "texture3D" : !strcmp(t, "samplerCube") ? "textureCube" : "texture2D";
                o << "layout(set = 1, binding = " << sN << ") uniform " << img << " t_s" << sN << ";\n";
                o << "layout(set = 1, binding = " << (32 + sN) << ") uniform sampler p_s" << sN << ";\n";
                o << "#define s" << sN << " " << t << "(t_s" << sN << ", p_s" << sN << ")\n";
            }
            o << "layout(location = 0) out vec4 fragColor;\n";
            // Vulkan clamps the reference to [0, 1] before comparing against a UNORM depth, so a point past the
            // far end of the shadow map (the reference above 1) compared as lit wherever the map held 1. D3D9's
            // lookup (and DXVK's, and nxShadow's step) leave it in shadow: the arms and weapon in first person
            // came out sunlit under a roof. T5_VK_SHADOW=sw uses the four-fetch nxShadow instead.
            static const bool sw = [] { const char *e = getenv("T5_VK_SHADOW"); return e && !strcmp(e, "sw"); }();
            if (sw)
                o << kShadowFn << "#define nxShadowLod(s, p) nxShadow(s, p)\n";
            else
                o << "#define nxShadow(s, p) vec4((p).z > 1.0 ? 0.0 : texture(sampler2DShadow(t_##s, nxCmp), (p)))\n"
                     "#define nxShadowLod(s, p) vec4((p).z > 1.0 ? 0.0 : textureLod(sampler2DShadow(t_##s, nxCmp), (p), 0.0))\n";
        } else {
            // A D3DCOLOR element is fetched as B8G8R8A8 and arrives in order: no nxBgraMask. An input with no
            // attribute location reads what an unfed one does in D3D9.
            for (auto &in : c.inputs) {
                int loc = NX_ShaderAttribLocation(in.second.first, in.second.second);
                std::string n = attribName(in.second.first, in.second.second);
                if (loc < 0) o << "const vec4 " << n << " = vec4(0.0, 0.0, 0.0, 1.0);\n";
                else         o << "layout(location = " << loc << ") in vec4 " << n << ";\n";
            }
            for (auto &ou : c.outputs)
                if (ou.second.first != D3DDECLUSAGE_POSITION && ou.second.first != D3DDECLUSAGE_POSITIONT)
                    o << "layout(location = " << nxVaryingLocation(ou.second.first, ou.second.second)
                      << ") out vec4 " << varyingName(ou.second.first, ou.second.second) << ";\n";
            for (int sN : c.samplers) {
                const char *t = samplerType(sN);
                const char *img = !strcmp(t, "sampler3D") ? "texture3D" : !strcmp(t, "samplerCube") ? "textureCube" : "texture2D";
                o << "layout(set = 1, binding = " << (16 + sN) << ") uniform " << img << " t_sv" << sN << ";\n";
                o << "layout(set = 1, binding = " << (48 + sN) << ") uniform sampler p_sv" << sN << ";\n";
                o << "#define sv" << sN << " " << t << "(t_sv" << sN << ", p_sv" << sN << ")\n";
            }
        }
        if (c.usedConst)
            o << "layout(set = 0, binding = " << (c.isPixel ? 1 : 0) << ", std140) uniform "
              << (c.isPixel ? "NxPsConst" : "NxVsConst") << " { vec4 " << c.cArr() << "[" << (c.maxConst + 1) << "]; };\n";
    } else {
    o << "#version 300 es\n";
    o << "precision highp float;\n";
    o << "precision highp int;\n";
    // ES 3.00 has no default precision for sampler3D.
    o << "precision highp sampler3D;\n";
    if (c.isPixel) {
        for (auto &in : c.inputs)  o << "in vec4 " << varyingName(in.second.first, in.second.second) << ";\n";
        for (int sN : c.samplers)  o << "uniform " << samplerType(sN) << " s" << sN << ";\n";
        o << "out vec4 fragColor;\n";
        // T5Jool: D3D9 hardware shadow maps. Sampling a depth texture there returns the comparison of
        // the coordinate's z with the stored depth (1 lit, 0 shadowed), filtered over four texels.
        // GLSL's sampler2D returns the depth itself, so the device marks the samplers that hold a depth
        // texture in nxShadowMask and this does the comparison and the filtering.
        o << "uniform int nxShadowMask;\n";
        // The sun shadow's texldl taps (four per pixel): with the filtered nxShadow each was four fetches, sixteen
        // in all, since 0.22, a real cost on the GPUs that run OpenGL ES. Here each tap is one compared fetch, as
        // many as 0.21 made, and the shader's own four taps still soften the edge. T5_GL_SHADOW=pcf filters each.
        static const bool pcf = [] { const char *e = getenv("T5_GL_SHADOW"); return e && !strcmp(e, "pcf"); }();
        o << kShadowFn << (pcf ? "#define nxShadowLod(s, p) nxShadow(s, p)\n"
                               : "#define nxShadowLod(s, p) vec4(step((p).z, textureLod(s, (p).xy, 0.0).r))\n");
        // Alpha test through discard (the core profile has no GL_ALPHA_TEST).
        o << "uniform int uAlphaTestFunc;\n";
        // T5Jool: 1 while the target is a 16-bit unorm format held as half floats (OpenGL ES has no
        // renderable RGBA16): a unorm target clamps what is written to 0..1, a float one does not.
        o << "uniform int nxClampOut;\n";
        o << "uniform float uAlphaRef;\n";
    } else {
#ifdef T5_GL_ANDROID
        // OpenGL ES has no GL_BGRA vertex format: a D3DCOLOR input arrives as B,G,R,A and is put back in
        // order here, for the locations the device marks in nxBgraMask (bit = attribute location).
        for (auto &in : c.inputs)  o << "in vec4 " << attribName(in.second.first, in.second.second) << "_in;\n";
        o << "uniform int nxBgraMask;\n";
#else
        for (auto &in : c.inputs)  o << "in vec4 " << attribName(in.second.first, in.second.second) << ";\n";
#endif
        for (auto &ou : c.outputs)
            if (ou.second.first != D3DDECLUSAGE_POSITION && ou.second.first != D3DDECLUSAGE_POSITIONT)
                o << "out vec4 " << varyingName(ou.second.first, ou.second.second) << ";\n";
        for (int sN : c.samplers)  o << "uniform " << samplerType(sN) << " sv" << sN << ";\n";
        o << "uniform vec2 nxHalfPixel;\n";
    }
    // Size the constant array to the highest register the shader references (not a blanket
    // 256). Relative addressing (c[a0.x+N]) forces maxConst to 255. The array sits in a
    // uniform block (NxVsConst / NxPsConst, std140: one vec4 per 16 bytes, the D3D9 register
    // file's own layout), which the device fills from a mapped buffer: plain uniforms cost
    // the driver several glUniform calls a draw, the largest item in the frame.
    if (c.usedConst)
        o << "layout(std140) uniform " << (c.isPixel ? "NxPsConst" : "NxVsConst") << " { vec4 "
          << c.cArr() << "[" << (c.maxConst + 1) << "]; };\n";
    }
    for (auto &d : c.defs) {
        // %.9g round-trips a float exactly; the ostream default of 6 digits does not.
        char v[4][32];
        for (int i = 0; i < 4; ++i) {
            snprintf(v[i], sizeof(v[i]), "%.9g", d.second[i]);
            // A GLSL float literal needs a '.' or exponent; "1" alone is an int.
            if (!strpbrk(v[i], ".eEn")) strcat(v[i], ".0");
        }
        o << "const vec4 c" << d.first << "_def = vec4(" << v[0] << ", " << v[1]
          << ", " << v[2] << ", " << v[3] << ");\n";
    }
    // c[a0 + N] reaches the shader's own def constants too, as in D3D9 (and DXVK, which writes them into the
    // constant buffer): reading the uniform array there gave whatever the game last set in those registers. The
    // rain in Cuba picks its corner offsets as c[a0 + 56] from defs c56..c59, and its quads were stretched into
    // streaks across the screen.
    if (c.usedRel) {
        o << "vec4 nxCRel(int i) {\n  i = clamp(i, 0, 255);\n";
        for (auto &d : c.defs)
            o << "  if (i == " << d.first << ") return c" << d.first << "_def;\n";
        o << "  return " << c.cArr() << "[i];\n}\n";
    }
    // Depth-prepass invariance: the prepass and the colour pass must compute the same
    // gl_Position.z bit for bit, which D3D9 guarantees and GLSL only does if told.
    if (!c.isPixel) o << "invariant gl_Position;\n";
    if (nxFloatEmu())
        o << kFloatFns;
    o << "void main() {\n";
#ifdef T5_GL_ANDROID
    if (!c.isPixel && !vk)
        for (auto &in : c.inputs) {
            std::string n = attribName(in.second.first, in.second.second);
            int loc = NX_ShaderAttribLocation(in.second.first, in.second.second);
            if (loc < 0)
                o << "  vec4 " << n << " = " << n << "_in;\n";
            else
                o << "  vec4 " << n << " = (nxBgraMask & " << (1 << loc) << ") != 0 ? " << n << "_in.zyxw : " << n
                  << "_in;\n";
        }
#endif
    for (int r : c.usedTemps) o << "  vec4 r" << r << " = vec4(0.0);\n";
    // Every output starts at 0: a component the shader never writes (v_COLOR1.w after a .xyz write) was left
    // undefined, which Adreno happens to read as 0 and Mali as whatever was there: particles streaked across
    // the screen in the Campaign on a Mali-G720.
    if (!c.isPixel)
        for (auto &ou : c.outputs)
            if (ou.second.first != D3DDECLUSAGE_POSITION && ou.second.first != D3DDECLUSAGE_POSITIONT)
                o << "  " << varyingName(ou.second.first, ou.second.second) << " = vec4(0.0);\n";
    if (c.usedA0)    o << "  ivec4 a0 = ivec4(0);\n";
    if (c.usedSink)  o << "  vec4 nxSink = vec4(0.0);\n";
    if (c.usedPred)  o << "  vec4 p0 = vec4(0.0);\n";
    if (c.usedDepth) o << "  vec4 nxDepth = vec4(gl_FragCoord.z);\n";
    o << body.str();
    if (!c.isPixel) {
        // D3D9 clip-space z is [0,w]; GL's is [-w,w]. Vulkan's is D3D9's.
        if (!vk)
            o << "  gl_Position.z = 2.0 * gl_Position.z - gl_Position.w;\n";
        // D3D9 puts pixel centres on whole coordinates, GL and Vulkan on halves: move the
        // geometry half a pixel right and down (in D3D9 clip space, y up) so each pixel
        // centre lands where D3D9 sampled it. nxHalfPixel is (1/W, -1/H) of the viewport,
        // set by the device per draw. The game's own 2D projection already subtracts half
        // a pixel (R_Set2D), so with the wrong sign every fullscreen pass moved the image a
        // whole texel up-left and the bloom and blur chains drifted off their sources.
        o << "  gl_Position.xy += nxHalfPixel * gl_Position.w;\n";
        // Every target is stored top row first (nx_d3d9_null.cpp, "Render targets").
        o << "  gl_Position.y = -gl_Position.y;\n";
    } else {
        if (c.usedDepth) o << "  gl_FragDepth = nxDepth.x;\n";
        // D3DCMP_*: 1=NEVER 2=LESS 3=EQUAL 4=LEQUAL 5=GREATER 6=NOTEQUAL 7=GEQUAL 8=ALWAYS.
        // Discard when the test fails; uAlphaTestFunc == 0 disables it.
        o << "  if (nxClampOut != 0) fragColor = clamp(fragColor, 0.0, 1.0);\n";
        o << "  if (uAlphaTestFunc != 0) {\n"
          << "    float aT = fragColor.a; bool passA = true;\n"
          << "    if      (uAlphaTestFunc == 1) passA = false;\n"
          << "    else if (uAlphaTestFunc == 2) passA = (aT <  uAlphaRef);\n"
          << "    else if (uAlphaTestFunc == 3) passA = (aT == uAlphaRef);\n"
          << "    else if (uAlphaTestFunc == 4) passA = (aT <= uAlphaRef);\n"
          << "    else if (uAlphaTestFunc == 5) passA = (aT >  uAlphaRef);\n"
          << "    else if (uAlphaTestFunc == 6) passA = (aT != uAlphaRef);\n"
          << "    else if (uAlphaTestFunc == 7) passA = (aT >= uAlphaRef);\n"
          << "    if (!passA) discard;\n"
          << "  }\n";
    }
    o << "}\n";

    if (info) {
        memset(info, 0, sizeof(*info));
        info->isPixel = c.isPixel;
        info->version = ver & 0xFFFF;
        for (int sN : c.samplers) {
            if (sN < 0 || sN >= 16) continue;
            info->samplerMask |= 1u << sN;
            info->samplerDim[sN] = (unsigned char)(c.samplerDim.count(sN) ? c.samplerDim.at(sN) : 2);
        }
        info->unknownOps = c.unknownOps;
        info->firstUnknownOp = c.firstUnknownOp;
        memcpy(info->constMask, c.constMask, sizeof(info->constMask));
        if (!c.isPixel)
            for (auto &in : c.inputs) {
                int loc = NX_ShaderAttribLocation(in.second.first, in.second.second);
                if (loc >= 0 && loc < 32)
                    info->inputMask |= 1u << loc;
            }
    }
    std::string out = o.str();
    char *ret = (char *)malloc(out.size() + 1);
    if (ret)
        memcpy(ret, out.c_str(), out.size() + 1);
    return ret;
}
