// (../nanomig/flash_tb.v for the C64: 8-bit reads, 64.125 and 31.5 MHz) The flash reader against a model of the flash chip: right data, and can a plain 0x03 read (what the FPGA does to load the
// next core) still get through afterwards? Run by run_tests.sh, on the original and the patched flash_dspi.v.
`timescale 1ns/1ps
module chip(input cs, input clk, inout di, inout d_o);
  function [7:0] at(input [23:0] a); at = a[7:0] ^ a[15:8] ^ {a[19:16], a[23:20]} ^ 8'h5a; endfunction
  reg cont = 0, oe2 = 0, oe1 = 0; reg [1:0] q; integer n; reg [7:0] cmd; reg [23:0] a; reg [7:0] m; reg [7:0] b;
  wire i0 = di === 1'b1 || di !== 1'b0 && rnd[0], i1 = d_o === 1'b1 || d_o !== 1'b0 && rnd[1]; reg [1:0] rnd = 0; always @(negedge clk) rnd = $random;
  assign di = oe2 ? q[0] : 1'bz; assign d_o = oe2 ? q[1] : oe1 ? q[1] : 1'bz;
  always @(negedge cs) begin n = cont ? 8 : 0; if(cont) cmd = 8'hbb; end
  always @(posedge cs) begin oe2 = 0; oe1 = 0; end
  always @(posedge clk) if(!cs) begin
    if(n < 8) cmd = {cmd[6:0], i0};
    else if(cmd == 8'hbb) begin
      if(n < 20) a = {a[21:0], i1, i0}; else if(n < 24) m = {m[5:0], i1, i0};
      if(n == 23) cont = m[5:4] == 2'b10;
    end else if(cmd == 8'h03 && n < 32) a = {a[22:0], i0};
    n = n + 1;
  end
  always @(negedge clk) if(!cs) begin
    if(cmd == 8'hbb && n >= 24) begin oe2 = 1; b = at(a + (n - 24) / 4); case((n - 24) % 4) 0: q = b[7:6]; 1: q = b[5:4]; 2: q = b[3:2]; 3: q = b[1:0]; endcase end
    if(cmd == 8'h03 && n >= 32) begin oe1 = 1; b = at(a + (n - 32) / 8); q = {b[7 - (n - 32) % 8], 1'b0}; end
  end
endmodule
module tb;
  parameter HOLD = 36; parameter FREE = 11; parameter AGAIN = 0; parameter real HALF = 7.797;    // half a clock of the reader: 64.125 MHz, or 9.259 for 54 MHz (--cta861)
  reg clk = 0, resetn = 0, cs = 0, ldr = 0, lcs = 1, lck = 0, ldi = 0; reg [23:0] addr = 0; wire ready, busy, fcs, di, d_o, h, w; wire [7:0] dout;
  // the hand-over, on its own clock (the phase varies from run to run)
  reg c28 = 0, r28 = 1, hs = 0, hb = 0; reg [7:0] hd = 0; wire fo, rn; real ph = 0; integer resets = 1;
  always #15.873 c28 = ~c28;
  wire lv; handover #(.FREE(FREE), .HOLD(HOLD), .AGAIN(AGAIN)) ho(c28, r28, hs, hb, hd, fo, rn, lv);
  task msg(input b1, input [7:0] d); begin @(negedge c28) hs = 1; hb = b1; hd = d; @(negedge c28) hs = 0; hb = 0; end endtask
  real rise = 0, off = 0; reg slow = 1; wire chipcs;
  integer mid = 0;
  // let go, the select line gets to the level fl after rise ns: 1 = a pull-up, 0 = it drifts down beside the running clock
  integer fl = 1; reg seen = 1;
  always @(fcs) if(fcs === 1'bz) begin if(slow != fl) begin : up #(rise) if(fcs === 1'bz) slow = fl; end end else slow = fcs;
  // the chip only sees it high when it was so for a while (XT25F64: 20 ns)
  always @(slow) if(!slow) seen = 0; else begin : high #20 if(slow) seen = 1; end
  assign chipcs = seen;
  integer i, k, wrong = 0; reg [31:0] c; reg [7:0] got; reg [7:0] e;
  always #HALF clk = ~clk;
  flash dut(clk, resetn && !(resets != 0 && fo),
`ifdef PINS
    resetn,
`elsif OLDPINS
    resetn,
`endif
    ready, addr, cs && !lv, dout, fcs, di, h, w, d_o, busy);
  // the reader's registers don't leave the reset at the same moment: a clock edge within skew ns of it finds the select line's register still held
  wire inner = dut.resetn;
  real skew = 0, woke = -1000; always @(posedge inner) woke = $realtime;
  always @(posedge clk) if($realtime - woke < skew && $realtime > woke) begin force dut.mspi_cs_i = 1'b1; #1 release dut.mspi_cs_i; end
  assign di = ldr ? ldi : 1'bz;
  chip u(ldr ? lcs : chipcs, ldr ? lck : ~clk, di, d_o);
  initial begin
    if($value$plusargs("ph=%f", ph)); if($value$plusargs("use=%d", resets)); if($value$plusargs("rise=%f", rise)); if($value$plusargs("off=%f", off)); if($value$plusargs("mid=%d", mid)); if($value$plusargs("fl=%d", fl)); if($value$plusargs("skew=%f", skew)); #(100 + ph) resetn = 1; r28 = 0; wait(ready); wait(!busy); #200;
    for(i = 0; i < 100; i = i + 1) begin
      addr = $random; @(negedge clk) cs = 1; wait(busy); @(negedge clk) cs = 0; wait(!busy); #60;
      e = u.at(addr); if(dout !== e) wrong = wrong + 1;
    end
    $display("100 reads, %0d wrong", wrong);
    if(mid) fork begin : rd forever begin addr = $random; @(negedge clk) cs = 1; wait(busy); @(negedge clk) cs = 0; wait(!busy); #500; end end join_none
    #(off) msg(1, 4); msg(0, "G"); msg(0, 8'ha5); wait(!rn); #(3 * ph) resetn = 0; ldr = 1; #50 lcs = 0; c = {8'h03, 24'h100000}; got = 0;
    for(k = 0; k < 40; k = k + 1) begin ldi = k < 32 ? c[31 - k] : 0; #20 lck = 1; if(k >= 32) got = {got[6:0], d_o}; #20 lck = 0; end
    if(got === u.at(24'h100000)) $display("the FPGA can load the next core"); else $display("THE FPGA CAN'T LOAD THE NEXT CORE: read %h", got); $finish;
  end
endmodule
