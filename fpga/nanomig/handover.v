// handover.v: lets the Pico load the next core of the flash chain (multicore-tango).
// It listens to the Pico's messages for NanoMig's sysctrl: "set value" (command 4), id "G", value 0xA5, and nothing else, pulls
// reconfig_n low. A module of its own, kept apart by syn_hier: the same few gates inside sysctrl.v made Gowin
// rearrange unrelated logic, 300 LUTs more, and the core no longer fitted.
module handover #(
  parameter FREE = 9,       // clocks between the two resets of the flash reader (the C64's needs 11, see below)
  parameter AGAIN = 0,      // 1: the 16 ones a second time
  parameter HOLD = 4        // clocks in the first of them (the C64 needs about 1 us)
) (
  input      clk,
  input      reset,
  input      strobe,          // a byte for sysctrl
  input      start,           // it is the first of a message: the command
  input [7:0] data,
  output reg flash_off,       // holds NanoMig's flash reader in its reset
  output     reconfig_n,
  output     leaving          // for a core that reads the flash chip all the time: no new reads from here on
) /* synthesis syn_hier = "hard" */;

reg [1:0] step;
reg       go;

// NanoMig leaves the flash chip in its "continuous read" mode, where it takes no commands, and the FPGA then can't load anything. Its
// reader ends that mode at the start (16 ones, 17 of its 85 MHz clocks after the reset), but enters it again with its first
// read (from clock 38; the C64's reader is the same at 64 MHz with a 32 MHz clock here). So: reset, 9 of our 28 MHz clocks (27 of its) without, reset again, and then the hand-over.
// The C64's drive reads its ROM from the flash chip all the time. A switch in the middle of a read (2026-12-24: the board hung between
// the C64 and the next core). In NanoMig's reader the reset lets go of the chip's select line; nothing pulls it up for sure, and waiting longer
// for that made it worse on the board (it hung at the first switch). In the C64 the pins stay driven (../c64/patch_flash.py): the first
// reset ends a read, the second one the start of the next. Simulated with every case in ../c64/run_tests.sh.
localparam ONCE = HOLD + FREE, TWICE = ONCE + 4;
localparam END = (AGAIN ? TWICE + FREE : ONCE) + 3;
reg [6:0] count;
wire last = count == END;
assign reconfig_n = !last;
assign leaving = go;
always @(posedge clk or posedge reset)
  if(reset) begin
    count <= 7'd0;
    flash_off <= 1'b0;
  end else if(go && !last) begin
    count <= count + 7'd1;
    flash_off <= count < HOLD || count >= ONCE && !(AGAIN && count >= TWICE && count < TWICE + FREE);
  end

always @(posedge clk or posedge reset)
  if(reset) begin
    step <= 2'd0;
    go <= 1'b0;
  end else if(strobe) begin
    if(start) step <= data == 8'd4 ? 2'd1 : 2'd0;
    else begin
      step <= step == 2'd1 && data == "G" ? 2'd2 : 2'd0;
      if(step == 2'd2 && data == 8'ha5) go <= 1'b1;
    end
  end
endmodule
