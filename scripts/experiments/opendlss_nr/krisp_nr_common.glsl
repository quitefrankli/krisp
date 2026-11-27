// History-free engine adapter for the OpenDLSS-NR feature format.
// The proxy, feature lanes, and tone upgrade follow the MIT-licensed demo shaders.
// SPDX-License-Identifier: MIT

layout(push_constant) uniform KrispNrParams {
  uint fullWidth;
  uint fullHeight;
  uint validWidth;
  uint validHeight;
  float paperWhite;
  float strength;
  uint seed;
  uint pad;
} params;

float roundF16(float value) {
  uint bits = floatBitsToUint(value);
  uint sign = bits & 0x80000000u;
  uint magnitude = bits & 0x7fffffffu;
  if (magnitude >= 0x7f800000u) return value;
  if (magnitude >= 0x477ff000u) return uintBitsToFloat(sign | 0x7f800000u);
  if (magnitude < 0x38800000u) {
    float scaled = roundEven(uintBitsToFloat(magnitude) * 16777216.0);
    return uintBitsToFloat(sign) + uintBitsToFloat(sign | floatBitsToUint(scaled * 0.000000059604644775390625));
  }
  uint lsb = (magnitude >> 13u) & 1u;
  uint rounded = (magnitude + 0xfffu + lsb) & ~0x1fffu;
  return uintBitsToFloat(sign | rounded);
}

float truncateHalf(float value) {
  uint bits = floatBitsToUint(value);
  uint signBit = (bits >> 16u) & 0x8000u;
  uint exponent = (bits >> 23u) & 0xffu;
  uint mantissa = bits & 0x7fffffu;
  uint halfBits;
  if (exponent == 0xffu) {
    halfBits = signBit | (mantissa != 0u ? 0x7e00u : 0x7c00u);
  } else {
    int halfExponent = int(exponent) - 112;
    if (halfExponent >= 31) halfBits = signBit | 0x7c00u;
    else if (halfExponent <= 0) {
      if (halfExponent < -10) halfBits = signBit;
      else halfBits = signBit | ((mantissa | 0x800000u) >> uint(14 - halfExponent));
    } else halfBits = signBit | (uint(halfExponent) << 10u) | (mantissa >> 13u);
  }
  return unpackHalf2x16(halfBits).x;
}

float finiteNonnegative(float value) {
  return (value == value && abs(value) <= 65504.0) ? max(value, 0.0) : 0.0;
}

float finiteValue(float value) {
  return (value == value && abs(value) <= 65504.0) ? value : 0.0;
}

float srgbEncode(float value) {
  float bounded = clamp(value, 0.0, 1.0);
  return bounded <= 0.0031308 ? 12.92 * bounded : 1.055 * pow(bounded, 1.0 / 2.4) - 0.055;
}

float srgbDecode(float value) {
  float bounded = clamp(value, 0.0, 1.0);
  return bounded <= 0.04045 ? bounded / 12.92 : pow((bounded + 0.055) / 1.055, 2.4);
}

float safePaperWhite() {
  return (params.paperWhite == params.paperWhite && params.paperWhite >= 0.05 && params.paperWhite <= 65504.0)
             ? params.paperWhite
             : 1.0;
}

float proxyComponent(float scene, float paper) {
  float value = finiteNonnegative(scene) / paper;
  if (value > 0.75) value = 0.75 + 0.25 * (1.0 - exp(-5.770780 * (value - 0.75)));
  return roundF16(srgbEncode(value));
}
