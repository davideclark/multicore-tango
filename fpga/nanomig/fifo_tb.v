// NanoMig's serial buffer (io_fifo.v): the one in logic against the one in block RAM (UART_FIFO_BSRAM, which our Amiga core
// uses and PPP goes through). Random traffic, bursts and resets; every output must be equal on every clock.
`timescale 1ns/1ps
module tb;
  reg clk = 0; always #5 clk = !clk;
  reg reset = 1, is = 0, ie = 0, os = 0, oe = 0; reg [7:0] in = 0;
  parameter D = 4;
  wire [7:0] oa, ob; wire [D-1:0] sa, sb, ua, ub; wire ea, eb, fa, fb;
  fifo_logic #(.DEPTH(D)) a(reset, in, clk, is, ie, clk, oa, os, oe, sa, ea, ua, fa);
  fifo_bsram #(.DEPTH(D)) b(reset, in, clk, is, ie, clk, ob, os, oe, sb, eb, ub, fb);
  integer n, bad = 0, moved = 0, fulls = 0, wr, rd, seed = 1;
  initial begin
    repeat(4) @(negedge clk); reset = 0;
    for(n = 0; n < 1000000; n = n + 1) begin
      @(negedge clk);
      if(!ea && !reset && (oa !== ob)) bad = bad + 1;
      if({sa, ea, ua, fa} !== {sb, eb, ub, fb}) bad = bad + 1;
      if(oe && !ea) moved = moved + 1;
      if(fa) fulls = fulls + 1;
      if(n % 512 == 0) begin wr = $random(seed) & 15; rd = $random(seed) & 15; end
      in = $random(seed);
      ie = !fa && (($random(seed) & 15) <= wr); oe = !ea && (($random(seed) & 15) <= rd);
      if(n % 3000 > 2000) begin ie = 0; oe = 0; is = !fa && ($random(seed) & 1); os = !ea && ($random(seed) & 1); end
      else begin is = 0; os = 0; end
      reset = n % 50000 > 49995;
    end
    $display("  depth %0d: %0d bytes taken, full %0d times, differences: %0d %s", D, moved, fulls, bad, bad ? "FAIL" : "PASS");
    $finish;
  end
endmodule
