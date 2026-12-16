/* One invocation per displayed window. The FFT remains in the source SSBO.
 * Reuse the spare butterfly buffer for the display and the original meter. */
static const char *display_source =
    "#version 310 es\n"
    "layout(local_size_x=1) in;\n"
    "layout(std430,binding=0) readonly buffer Raw { vec2 bins[]; };\n"
    "layout(std430,binding=1) writeonly buffer Display { vec2 field[]; };\n"
    "void main() {\n"
    "    float total = 0.0, peak = 0.0;\n"
    "    vec2 anchor = vec2(0.0);\n"
    "    for (int k=1; k<512; ++k) {\n"
    "        float power = dot(bins[k], bins[k]);\n"
    "        total += power;\n"
    "        if (k<24 && power>peak) { peak=power; anchor=bins[k]; }\n"
    "    }\n"
    /* Require a resolved peak above rumble. Fade with peak concentration
     * and absolute level, independently of the broadband peak meter. */
    "    float strength = sqrt(peak);\n"
    "    float confidence = smoothstep(0.045,0.12,peak/max(total,1e-20))\n"
    "        * smoothstep(0.00025,0.001,strength);\n"
    "    if (dot(bins[1],bins[1]) >= peak) confidence=0.0;\n"
    "    field[0]=vec2(confidence,0.0);\n"
    "    vec2 reference = anchor / max(strength,1e-12);\n"
    "    for (int k=1; k<24; ++k) {\n"
    "        vec2 c=bins[k];\n"
    "        field[24+k]=c;\n"
    /* Weak low powers can dominate the polynomial near zero. Apply a
     * relative taper before the common rotation, never to the raw bins. */
    "        float weight=smoothstep(0.015,0.045,length(c)/max(strength,1e-12));\n"
    "        field[k]=weight*vec2(dot(c,reference),c.y*reference.x-c.x*reference.y);\n"
    "    }\n"
    "}\n";
