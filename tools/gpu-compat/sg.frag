#version 450
#extension GL_KHR_shader_subgroup_basic : require
#extension GL_KHR_shader_subgroup_ballot : require
#extension GL_KHR_shader_subgroup_shuffle : require
#extension GL_KHR_shader_subgroup_arithmetic : require
layout(location=0) out vec4 o;
void main(){
  float sz = float(gl_SubgroupSize);
  float act = float(subgroupBallotBitCount(subgroupBallot(true)));
  float sh = subgroupShuffle(float(gl_SubgroupInvocationID), 0u) == 0.0 ? 1.0 : 0.0;
  float sum = subgroupAdd(1.0);
  o = vec4(sz/255.0, act/255.0, sh*0.5 + (sum==act?0.5:0.0), 1.0);
}
