"""Prepare the generated RSX fragment decompiler source."""

from prepare_fragment_precision import prepare as prepare_fragment_precision
import prepare_texture_gamma
import prepare_shadow_sampling
from prepare_texcoord_varyings import prepare_fragment_inputs, prepare_vertex_outputs


def prepare(sdk, output):
    """Prepare matching interpolants and translate guest fragment operations to HLSL."""
    fp_source = sdk / 'libs/video/rsx_fp_decompiler.c'
    prepare_vertex_outputs(sdk, output)
    fp_text = prepare_fragment_inputs(fp_source.read_text(encoding='utf-8'))

    # The masked register write must select a lane without arithmetic on the
    # inactive value. A lerp can propagate NaNs/Infs or round an active value.
    for old, new in (
        ('''                        /* Per-component select gated by the CC sign test.
                         * lerp(dst, _v, mask) == mask ? _v : dst since the
                         * mask is exactly 0.0/1.0 from the bool->float cast. */''',
         '                        /* Select register lanes by the CC sign test. */'),
        (r'''                                 "      float4 _p = (float4)((cc%u).%s %s (float4)0.0);\n"
                                 "      %s[%u].%s = lerp(%s[%u].%s, _v.%s, _p.%s);\n",
                                 cc_read, cswz, cmp_op,
                                 reg, dst_idx, m, reg, dst_idx, m, m, m);''',
         r'''                                 "      bool4 _p = (cc%u).%s %s (float4)0.0;\n"
                                 "      %s[%u].%s = _p.%s ? _v.%s : %s[%u].%s;\n",
                                 cc_read, cswz, cmp_op,
                                 reg, dst_idx, m, m, m, reg, dst_idx, m);'''),
    ):
        if fp_text.count(old) != 1:
            raise ValueError('Pinned fragment predicate emission changed')
        fp_text = fp_text.replace(old, new)

    for old, new in (
        ('float4 r[48]; float4 h[48];',
         'float4 r[64] = (float4[64])0; float4 h[64] = (float4[64])0;'),
        (r'        "    [unroll] for (int _i = 0; _i < 48; _i++) { r[_i] = (float4)0; h[_i] = (float4)0; }\n"',
         ''),
    ):
        if fp_text.count(old) != 1:
            raise ValueError('Pinned fragment register declaration changed: ' + old)
        fp_text = fp_text.replace(old, new)

    # DDX and DDY take the derivative of the swizzled, modified source. The
    # common writeback applies the destination mask, scale and predicate.
    arithmetic = '        case OP_FRC: snprintf(rhs, sizeof(rhs), "frac(%s)", a); break;'
    if fp_text.count(arithmetic) != 1:
        raise ValueError('Pinned fragment arithmetic anchor changed')
    fp_text = fp_text.replace(arithmetic, arithmetic + '''
        case OP_DDX: snprintf(rhs, sizeof(rhs), "ddx(%s)", a); break;
        case OP_DDY: snprintf(rhs, sizeof(rhs), "ddy(%s)", a); break;''')
    fp_text = prepare_fragment_precision(fp_text)
    return prepare_shadow_sampling.fragment(prepare_texture_gamma.fragment(fp_text))
