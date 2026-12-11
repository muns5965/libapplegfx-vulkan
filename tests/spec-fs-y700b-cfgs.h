/* PSO 31 g7-spec-cfg result=nomatch configs of the Dec-12 Y700 internet-on run (lagfx log lines 516, 1172, 1174, 1182, 1184): 3 distinct masked keys.
   1174 and 1184 differ only in the unmasked bytes 50..51; 1172 and 1182 differ only in the unmasked bytes 49..51 and carry the same masked key as the rejected s03. SPDX-License-Identifier: MIT */
static const char *const k_y700b_cfgs[] = {
    "1500000000000000000000000101ff000000000000000000000000000000ff000001030001010100000000010000000000000000",
    "1500000000000000000000000101ff000000000000000000000000000000ff00000103000101010000000001000000000000803f",
};
/* 1172 / 1182: masked key of the rejected s03 (module differs from the original by 1/255 on fmt97, reproduced on the Y700 bundle: 9 of 18 comparisons differ) -> stays unmatched */
static const char *const k_y700b_rejected[] = {
    "0000000000000000000000000000ff000000000000000000000000000000ff0000003b0000010000010000010000000000bf4100",
    "0000000000000000000000000000ff000000000000000000000000000000ff0000003b0000010000010000010000000000000000",
};
