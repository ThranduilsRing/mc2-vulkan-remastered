// Scalar transfer functions shared with the CPU doctests (Slang shader twin
// of hdr_transfer.glsl; the GLSL file stays for its C++ consumer in
// RenderCore/hdr_capture.h). Float versions only -- see SLANG-CONVERT batch 02.
float hdrDecode(float x)
{
    return x <= 0.04045 ? x / 12.92 : pow((x + 0.055) / 1.055, 2.4);
}

float hdrEncode(float x)
{
    return x <= 0.0031308 ? x * 12.92 : 1.055 * pow(x, 1.0 / 2.4) - 0.055;
}

// The UI target stores encoded premultiplied RGB and scene coverage. Composite
// in SDR's encoded domain before decoding, including RGB with zero coverage.
float hdrUiComposite(float scene, float ui, float alpha)
{
    return hdrDecode(hdrEncode(scene) * (1.0 - alpha) + ui);
}

float hdrPq(float nits)
{
    float p = pow(nits > 0.0 ? nits / 10000.0 : 0.0, 2610.0 / 16384.0);
    return pow((3424.0 / 4096.0 + (2413.0 / 128.0) * p) /
               (1.0 + (2392.0 / 128.0) * p), 2523.0 / 32.0);
}

float hdrPqInverse(float pq)
{
    float p = pow(pq, 32.0 / 2523.0);
    float n = p - 3424.0 / 4096.0;
    return 10000.0 * pow((n > 0.0 ? n : 0.0) / (2413.0 / 128.0 - (2392.0 / 128.0) * p), 16384.0 / 2610.0);
}

// BT.2390 zero-black PQ Hermite EETF. Set source PQ maximum to 3*target-2*knee,
// so the standard knee KS=1.5*maxLum-0.5 lands at 0.75*peak in luminance.
// Preserve paper white even when the display's peak is close to paper white.
float hdrEetf(float y, float peak, float paper)
{
    float knee = 0.75 * peak > 1.0 ? 0.75 * peak : 1.0;
    if (y <= knee) return y;
    if (peak <= knee) return peak;
    float pqPeak = hdrPq(peak * paper);
    float pqKnee = hdrPq(knee * paper);
    float sourceMax = 3.0 * pqPeak - 2.0 * pqKnee;
    float ks = pqKnee / sourceMax;
    float t = (hdrPq(y * paper) / sourceMax - ks) / (1.0 - ks);
    if (t >= 1.0) return peak;
    float t2 = t * t;
    float t3 = t2 * t;
    float mapped = (2.0 * t3 - 3.0 * t2 + 1.0) * ks +
        (t3 - 2.0 * t2 + t) * (1.0 - ks) + (-2.0 * t3 + 3.0 * t2) * pqPeak / sourceMax;
    float result = hdrPqInverse(mapped * sourceMax) / paper;
    return result < peak ? result : peak;
}
