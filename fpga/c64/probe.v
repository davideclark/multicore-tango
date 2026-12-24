// Test builds only (patch_c64.py --probe): what the C64's processor does, as text on the Tang's USB serial port (115200 baud, pin 69).
// Runs on the board's 27 MHz, so it also reports when the C64's clock stands.   Read with probe.py.
//   T<1 = the first ones after a reset>            then 512 lines, one per processor cycle:
//   C<flags: 1 IRQ, 2 write><data><address>
//   S<state 24 bits><C64 clocks in 10 ms><processor cycles><memory accesses><frames>     the counters are 16 bits, running (frames: 8)
module probe #(parameter DIV = 234, TICK = 270000)(
  input clk, output reg tx = 1,
  input clk_sys, input reset_n, input en, input we, input irq_n, input [15:0] addr, input [7:0] din, input [7:0] dout,
  input mem_ce, input vsync, input [23:0] state);

  // -- the C64's side
  reg [31:0] mem [0:511]; reg [8:0] wa = 0; reg full = 0, first = 1; reg [2:0] again = 0; reg rearm = 0;
  reg [15:0] cycles = 0, accesses = 0, clocks = 0; reg [7:0] frames = 0; reg ce1 = 0, vs1 = 0;
  always @(posedge clk_sys) begin
    clocks <= clocks + 1'd1; again <= {again[1:0], rearm}; ce1 <= mem_ce; vs1 <= vsync;
    if(mem_ce && !ce1) accesses <= accesses + 1'd1;
    if(vsync && !vs1) frames <= frames + 1'd1;
    if(en) cycles <= cycles + 1'd1;
    if(!reset_n) begin wa <= 0; full <= 0; first <= 1; end
    else if(!full) begin
      if(en) begin wa <= wa + 1'd1; if(&wa) full <= 1; end
    end else if(again[2] != again[1]) begin full <= 0; first <= 0; end
  end
  always @(posedge clk_sys) if(en && !full) mem[wa] <= {6'd0, we, ~irq_n, we ? dout : din, addr};

  // -- the serial port's side
  reg [31:0] q; reg [9:0] ra = 0; always @(posedge clk) q <= mem[ra[8:0]];
  reg [18:0] tick = 0; reg [15:0] c0 = 0, c1 = 0, last = 0, per = 0; reg [1:0] f = 0; reg [23:0] st = 0;
  always @(posedge clk) begin
    f <= {f[0], full}; st <= state; c0 <= clocks; c1 <= c0;
    if(tick == TICK - 1) begin tick <= 0; per <= c1 - last; last <= c1; end else tick <= tick + 1'd1;
  end
  reg [7:0] kind; reg [87:0] line; reg [4:0] left = 0;       // a letter, up to 22 hex digits, a new line
  reg [8:0] sh = 0; reg [3:0] bits = 0; reg [8:0] cnt = 0; reg head = 0, tail = 0;
  reg [2:0] step = 0; reg [22:0] pause = 0;
  function [7:0] hex(input [3:0] v); hex = v < 10 ? 8'h30 + v : 8'h37 + v; endfunction
  wire idle = !head && !tail && left == 0 && bits == 0;
  always @(posedge clk) begin
    if(bits != 0) begin
      if(cnt == DIV - 1) begin cnt <= 0; {sh, tx} <= {1'b1, sh}; bits <= bits - 1'd1; end else cnt <= cnt + 1'd1;
    end else if(head) begin sh <= {kind, 1'b0}; bits <= 11; head <= 0; end
    else if(left != 0) begin sh <= {hex(line[87:84]), 1'b0}; bits <= 11; line <= line << 4; left <= left - 1'd1; end
    else if(tail) begin sh <= {8'h0a, 1'b0}; bits <= 11; tail <= 0; end
    else case(step)
      0: begin pause <= 0; step <= 1; kind <= "S"; line <= {st, per, cycles, accesses, frames, 8'd0}; left <= 20; head <= 1; tail <= 1; end
      1: begin pause <= pause + 1'd1; ra <= 0; if(f[1]) begin step <= 2; kind <= "T"; line <= {3'd0, first, 84'd0}; left <= 1; head <= 1; tail <= 1; end
           else if(pause == 20 * TICK) step <= 0; end
      2: step <= 3;                                           // the memory needs a clock
      3: begin kind <= "C"; line <= {q[27:0], 60'd0}; left <= 7; head <= 1; tail <= 1; ra <= ra + 1'd1; step <= ra == 511 ? 4 : 2; end
      4: begin rearm <= ~rearm; pause <= 0; step <= 5; end
      default: begin pause <= pause + 1'd1; if(!f[1] || pause == TICK) step <= 0; end
    endcase
  end
endmodule
