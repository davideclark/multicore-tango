// handover.v: lets the Pico load the next core of the flash chain (multicore-tango).
// It listens to the Pico's messages for NanoMig's sysctrl: "set value" (command 4), id "G", value 0xA5, and nothing else, pulls
// reconfig_n low. A module of its own, kept apart by syn_hier: the same few gates inside sysctrl.v made Gowin
// rearrange unrelated logic, 300 LUTs more, and the core no longer fitted.
module handover (
  input      clk,
  input      reset,
  input      strobe,          // a byte for sysctrl
  input      start,           // it is the first of a message: the command
  input [7:0] data,
  output     reconfig_n
) /* synthesis syn_hier = "hard" */;

reg [1:0] step;
reg       go;
assign reconfig_n = !go;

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
