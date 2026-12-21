
	struct Out {
		float4 pos : SV_Position;
		float4 col0 : COLOR0;
		float4 col1 : COLOR1;
		float4 uv : TEXCOORD0;
	};
	Out main(uint id : SV_VertexID) {
		float2 uv = float2((id << 1) & 2, id & 2);
		Out o = (Out)0;
		o.pos = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
		o.uv = float4(uv, 0, 0);
		return o;
	}