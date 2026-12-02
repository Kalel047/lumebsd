/* Gerado de app/lume-motor/papel.glsl; não edite. */
#define LUME_PAPEL_GLSL \
    "float lume_hash(vec2 p)\n" \
    "{\n" \
    "    return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453);\n" \
    "}\n" \
    "float lume_ruido(vec2 p)\n" \
    "{\n" \
    "    vec2 i = floor(p);\n" \
    "    vec2 f = fract(p);\n" \
    "    f = f * f * (3.0 - 2.0 * f);\n" \
    "    return mix(mix(lume_hash(i), lume_hash(i + vec2(1.0, 0.0)), f.x),\n" \
    "               mix(lume_hash(i + vec2(0.0, 1.0)), lume_hash(i + vec2(1.0, 1.0)), f.x), f.y);\n" \
    "}\n" \
    "float lume_fibras(vec2 p)\n" \
    "{\n" \
    "    return 0.40 * lume_ruido(p * vec2(0.07, 0.55))\n" \
    "         + 0.30 * lume_ruido(p * vec2(0.55, 0.07))\n" \
    "         + 0.15 * lume_ruido(p * 0.9)\n" \
    "         + 0.15 * lume_hash(floor(p));\n" \
    "}\n" \
    "float lume_grao(float x, float n, float grao)\n" \
    "{\n" \
    "    return clamp(x + grao * 0.16 * n * 4.0 * x * (1.0 - x), 0.0, 1.0);\n" \
    "}\n" \
    "vec3 lume_folha(vec3 papel, float n, float grao)\n" \
    "{\n" \
    "    return papel * (1.0 + grao * 0.045 * n);\n" \
    "}\n" \
    ""
