// tmds.v: 8b/10b DVI encoder
module tmds (input clk, input [7:0] d, input [1:0] c, input de, output reg [9:0] q);
reg signed [4:0] bias = 0;
wire [3:0] ones = d[0]+d[1]+d[2]+d[3]+d[4]+d[5]+d[6]+d[7];
wire xn = ones > 4 || (ones == 4 && !d[0]);
wire [8:0] m;
assign m[0] = d[0]; assign m[8] = ~xn;
genvar i; generate for(i = 1; i < 8; i = i + 1) begin : gm assign m[i] = m[i-1] ^ d[i] ^ xn; end endgenerate
wire signed [4:0] diff = $signed({1'b0, m[0]+m[1]+m[2]+m[3]+4'd0+m[4]+m[5]+m[6]+m[7]}) * 2 - 5'sd8;
always @(posedge clk)
  if(!de) begin bias <= 0; q <= c == 0 ? 10'b1101010100 : c == 1 ? 10'b0010101011 : c == 2 ? 10'b0101010100 : 10'b1010101011; end
  else if(bias == 0 || diff == 0) begin q <= {~m[8], m[8], m[8] ? m[7:0] : ~m[7:0]}; bias <= m[8] ? bias + diff : bias - diff; end
  else if((bias > 0) == (diff > 0)) begin q <= {1'b1, m[8], ~m[7:0]}; bias <= bias + (m[8] ? 5'sd2 : 5'sd0) - diff; end
  else begin q <= {1'b0, m[8], m[7:0]}; bias <= bias - (m[8] ? 5'sd0 : 5'sd2) + diff; end
endmodule
