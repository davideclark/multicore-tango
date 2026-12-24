// iverilog -g2012 -o t handover.v handover_tb.v && vvp t
`timescale 1ns/1ns
module tb;
reg clk = 0, reset = 0, strobe = 0, start = 0; reg [7:0] data = 0; wire rn, fo; integer bad = 0, i;
always #17 clk = ~clk;
handover dut(clk, reset, strobe, start, data, fo, rn, );
task b(input s, input [7:0] d); begin @(negedge clk); strobe = 1; start = s; data = d; @(negedge clk); strobe = 0; start = 0; repeat(3) @(negedge clk); end endtask
task msg(input [7:0] c, input [7:0] i, input [7:0] v); begin b(1, c); b(0, i); b(0, v); end endtask
task want(input e, input [8*30-1:0] t); begin repeat(40) @(negedge clk); if(rn !== e) begin bad = bad + 1; $display("WRONG: %0s: reconfig_n %b", t, rn); end end endtask
initial begin
  #1 reset = 1; want(1, "in reset"); repeat(4) @(negedge clk); reset = 0; @(negedge clk); want(1, "after reset");
  for(i = 0; i < 256; i = i + 1) if(i != "G") msg(4, i, 8'ha5);  want(1, "other ids");
  for(i = 0; i < 256; i = i + 1) if(i != 8'ha5) msg(4, "G", i);  want(1, "other values");
  for(i = 0; i < 256; i = i + 1) if(i != 4) msg(i, "G", 8'ha5);  want(1, "other commands");
  b(1, 4); b(0, "X"); b(0, "G"); b(0, 8'ha5); want(1, "G later in the message");
  b(1, 4); b(0, "G"); b(0, 0); b(0, 8'ha5); want(1, "value one byte late");
  b(1, 4); b(0, "G"); b(1, 8'ha5); want(1, "a new message starts");
  msg(4, "G", 8'ha5); want(0, "the hand-over"); msg(4, "G", 0); want(0, "it stays");
  reset = 1; want(1, "reset"); $display("%0d wrong", bad); $finish;
end
endmodule
