// sdram8.v against a model of the memory chip (CL 2, burst 1): random writes and reads, with the wires' delay varied.  Run by sdram.sh
`timescale 1ns/1ps
module chip(input clk, input [3:0] cmd, input [10:0] a, input [1:0] ba, input [3:0] dqm, inout [31:0] dq);
  reg [31:0] mem [0:65535]; reg [10:0] row [0:3]; reg rd = 0; reg [15:0] at; reg [31:0] q; reg oe = 0; integer i;
  function [15:0] ix(input [1:0] b, input [7:0] c); ix = {b, row[b][5:0], c}; endfunction
  assign dq = oe ? q : 32'bz;
  always @(posedge clk) begin
    rd <= 0;
    // data: from 6 ns after the clock (tAC) until 2.5 ns after the next one (tOH)
    if(rd) begin fork begin #6 q = mem[at]; oe = 1; end join_none end else if(oe) begin fork begin #2.5 q = 32'hxxxxxxxx; #3.5 oe = 0; end join_none end
    case(cmd)
      4'b0011: row[ba] <= a;
      4'b0101: begin rd <= 1; at <= ix(ba, a[7:0]); end
      4'b0100: for(i = 0; i < 4; i = i + 1) if(!dqm[i]) mem[ix(ba, a[7:0])][i*8 +: 8] = dq[i*8 +: 8];
    endcase
  end
endmodule
module tb;
  parameter real OUT = 3.7, WAY = 1.0, BACK = 1.0;   // the clock's way out; the other wires' way out beyond the register; the data's way back
  reg clk = 0; always #7.9365 clk = ~clk;
  reg rst = 0, ce = 0, we = 0, rf = 0; reg [22:0] addr = 0; reg [7:0] din = 0; wire [7:0] dout; wire dv, ready, cs, w, r, c, cke; wire [10:0] a; wire [3:0] m; wire [1:0] ba; wire [31:0] dq;
  wire #OUT mclk = ~clk; wire [3:0] #WAY xc = {cs, r, c, w}; wire [10:0] #WAY xa = a; wire [1:0] #WAY xb = ba; wire [3:0] #WAY xm = m;
  sdram8 dut(.sd_clk(), .sd_cke(cke), .sd_data(dq), .sd_addr(a), .sd_dqm(m), .sd_ba(ba), .sd_cs(cs), .sd_we(w), .sd_ras(r), .sd_cas(c),
    .clk(clk), .reset_n(rst), .ready(ready), .addr(addr), .din(din), .dout(dout), .dout_valid(dv), .refresh(rf), .ce(ce), .we(we));
  // the two directions have their own delays
  wire [31:0] cdq; wire #WAY xo = dut.sd_data_oe; wire [31:0] #WAY xd = dut.sd_data_out;
  assign cdq = xo ? xd : 32'bz;
  chip u(mclk, xc, xa, xb, xm, cdq);
  wire coe; assign #BACK coe = u.oe; wire [31:0] #BACK cq = u.q; assign dq = coe ? cq : 32'bz;
  reg [7:0] want [0:4095]; reg [4095:0] known = 0; integer i, k, wrong = 0, reads = 0;
  task cyc(input wr, input [22:0] ad, input [7:0] d); begin @(posedge clk) #1 addr = ad; din = d; we = wr; ce = 1; repeat(6) @(posedge clk); #1; 
    if(!wr) begin reads = reads + 1; if(dout !== want[ad[11:0]]) wrong = wrong + 1; end ce = 0; repeat(2) @(posedge clk); end endtask
  initial begin
    #100 rst = 1; wait(ready); repeat(20) @(posedge clk);
    for(i = 0; i < 4096; i = i + 1) begin want[i] = $random; cyc(1, i, want[i]); end
    for(i = 0; i < 4096; i = i + 1) begin k = $random; k = k & 4095; if(i & 1) begin want[k] = $random; cyc(1, k, want[k]); end else cyc(0, k, 0); end
    $display("way out %0.1f back %0.1f: %0d of %0d reads wrong", WAY, BACK, wrong, reads); $finish;
  end
endmodule
