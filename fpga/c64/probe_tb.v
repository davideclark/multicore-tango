`timescale 1ns/1ps
module tb;
  reg clk = 0, cs = 0; always #18.5 clk = ~clk; always #15.87 cs = ~cs; wire tx; reg rst = 0; reg [4:0] d = 0; reg [15:0] a = 16'hfffc;
  always @(posedge cs) begin d <= d + 1; if(rst && d == 31) a <= a + 1; end
  probe #(4, 2700) p(clk, tx, cs, rst, d == 31, a[0], 1'b1, a, a[7:0], ~a[7:0], d[3], 1'b0, 24'habcdef);
  reg [7:0] b; integer i; always @(negedge tx) begin #(4*37*1.5); for(i = 0; i < 8; i = i + 1) begin b[i] = tx; #(4*37); end $write("%c", b); end
  initial begin #100000 rst = 1; #6000000 rst = 0; #50000 rst = 1; #5000000 $finish; end
endmodule
