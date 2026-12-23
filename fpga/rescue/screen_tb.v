// one frame of rescue.v's screen as a list of pixels (P1 bitmap), for a look at the font and the edges
`timescale 1ns/1ps
module tb;
  reg clk = 0; always #18 clk = ~clk;
  wire [10:0] a; reg [6:0] ch; wire [2:0] rgb; wire hs, vs, de; reg [6:0] t [0:2047];
  screen s(clk, a, ch, rgb, hs, vs, de);
  always @(posedge clk) ch <= t[a];
  integer i, f, n = 0, frame = 0; reg v0 = 1; reg [8*45:1] l;
  task line(input integer row, input [8*45:1] x); for(i = 0; i < 45; i = i + 1) t[row * 64 + i] = x[8*(45-i)-1 -: 7]; endtask
  initial begin
    for(i = 0; i < 2048; i = i + 1) t[i] = 32;
    line(0,  "[First row, 45 characters wide 0123456789 ab]"); line(3,  " MULTICORE TANGO RESCUE 1                    ");
    line(5,  " ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123456789       "); line(6,  " abcdefghijklmnopqrstuvwxyz .,:;!?()+-*/=%#  ");
    line(29, "[Last row                                   ]");
    f = $fopen("screen.pbm"); $fwrite(f, "P1\n720 480\n");
  end
  always @(posedge clk) begin
    v0 <= vs; if(v0 && !vs) frame = frame + 1;
    if(frame == 1 && de) begin $fwrite(f, "%0d\n", rgb[0]); n = n + 1; end
    if(frame == 2) begin $display("SCREEN %0d pixels", n); $finish; end
  end
endmodule
