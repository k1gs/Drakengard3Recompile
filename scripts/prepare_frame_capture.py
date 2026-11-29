"""Delegate final display image encoding while the renderer owns the mapped readback."""


def prepare(text):
    function = 'static void dump_backbuffer_bmp(void)\n{'
    if text.count(function) != 1:
        raise ValueError('Pinned D3D12 display readback changed')

    start = text.index('    FILE* f = fopen(path, "wb");', text.index(function))
    end = text.index('        char ops_path[540];', start)
    encoder = text[start:end]
    if ('/* BMP is bottom-up */' not in encoder or
            'row[x*3+0] = src[x*4+2];' not in encoder or
            not encoder.endswith('        fclose(f);\n')):
        raise ValueError('Pinned RGBA display screenshot encoder changed')

    write = '''    if (port_write_frame_bmp(path, (const unsigned char*)mapped,
                             s_d3d.width, s_d3d.height, s_d3d.readback_pitch,
                             s_dump_name == NULL)) {
'''
    return '#include "diagnostics/frame_capture.h"\n' + text[:start] + write + text[end:]
