struct VsToPs {
	float4 pos : SV_POSITION;
	float4 col0 : COLOR0;
	float4 col1 : COLOR1;
	float4 tex0 : TEXCOORD0;
};
cbuffer D3D9ConstF : register(b0) { float4 c[16]; };
cbuffer D3D9PsMeta : register(b1) { uint4 psMeta; };
Texture2D g_tex0:register(t0); SamplerState g_smp0:register(s0);
float4 _mcTexFix(float4 v, uint b) { if ((psMeta.w & b) == 0u) return v; float z = 1.0f - v.x; return float4(z, z, z, 1.0f); }
[earlydepthstencil]
float4 main(VsToPs inp) : SV_TARGET {
	float4 r0=0,r1=0,r2=0,r3=0,r4=0,r5=0,r6=0,r7=0,r8=0,r9=0,r10=0,r11=0,r12=0,r13=0,r14=0,r15=0;
	float4 r16=0,r17=0,r18=0,r19=0,r20=0,r21=0,r22=0,r23=0,r24=0,r25=0,r26=0,r27=0,r28=0,r29=0,r30=0,r31=0;
	float4 oColor=inp.col0, oColorExtra=0;
	float4 vCol0 = inp.tex0;
	r0 = _mcTexFix(g_tex0.Sample(g_smp0, (vCol0).xy), 1u);
	r0.x = (r0.xxxx + (-c[0].zzzz)).x;
	r0.y = (abs((c[0].wwww).x) > 1e-20f ? rcp((c[0].wwww).x) : 0.0f);
	r0.x = (r0.yyyy * r0.xxxx).x;
	r0.y = ((-c[0].xxxx) + c[0].yyyy).y;
	r0.x = (r0.xxxx * (-r0.yyyy) + c[0].yyyy).x;
	r0.x = (abs((r0.xxxx).x) > 1e-20f ? rcp((r0.xxxx).x) : 0.0f);
	r0.y = (c[0].xxxx * c[0].yyyy).y;
	oColor = (r0.xxxx * r0.yyyy);
	float4 _mcOut = oColor;
	return _mcOut;
}
