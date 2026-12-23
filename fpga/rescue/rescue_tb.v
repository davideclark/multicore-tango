// rescue.v against a model of the flash chip, driven as the Pico does (20 MHz SPI): iverilog -g2012 -DSIM
`timescale 1ns/1ps
module chip(input cs, ck, si, output reg so);          // the commands we use; starts in continuous read, as NanoMig leaves it
  reg [7:0] m [0:24'h7fffff]; reg cont = 1, wel = 0; integer bn = 0, busy_until = 0, bad = 0, ones = 0; reg [31:0] h; reg [7:0] c, pg[0:255]; integer pn, i; reg [23:0] a; reg [7:0] o;
  integer hang = 0;
  always @(negedge cs) begin bn = 0; pn = 0; ones = 0; end
  always @(posedge ck) if(!cs) begin
    h = {h[30:0], si}; ones = si ? ones + 1 : 0; bn = bn + 1;
    if(!cont) begin
      if(bn == 8) c = h[7:0];
      if(bn == 32) a = h[23:0];
      if(bn > 32 && c == 2 && bn % 8 == 0) begin pg[pn % 256] = h[7:0]; pn = pn + 1; end
    end
  end
  always @(negedge ck) if(!cs && !cont) begin
    if(c == 8'h9f && bn >= 8) begin o = bn < 16 ? 8'h0b : bn < 24 ? 8'h40 : 8'h17; so = o[7 - bn % 8]; end
    else if(c == 5 && bn >= 8) so = bn % 8 == 7 ? ($time < busy_until) : 1'b0;
    else if(c == 3 && bn >= 32) begin o = m[a + (bn - 32) / 8]; so = o[7 - bn % 8]; end
  end
  always @(posedge cs) if($time > 0) begin
    if(cont) begin if(ones >= 16) cont = 0; end
    else if($time < busy_until && c != 5) begin bad = bad + 1; $display("chip: command %h while busy", c); end
    else if(c == 6 && bn == 8) wel = 1;
    else if(c == 8'hd8 && bn == 32) begin if(!wel) bad = bad + 1; else for(i = 0; i < 65536; i = i + 1) m[{a[23:16], 16'd0} + i] = 8'hff; wel = 0; busy_until = hang ? 2000000000 : $time + 60000; end
    else if(c == 2) begin if(!wel || pn != 256) bad = bad + 1; else for(i = 0; i < 256; i = i + 1) m[a + i] = m[a + i] & pg[i]; wel = 0; busy_until = $time + 20000; end
  end
endmodule
module tb;
  reg clk = 0; always #18.5185 clk = ~clk;
  reg ss = 1, sck = 0, mosi = 0; wire miso, rn, fcs, fck, fsi, fso;
  rescue #(.GO_BIT(16), .SLOW(14)) dut(.sys_clk(clk), .reconfig_n(rn), .led(), .companion_ss(ss), .companion_clk(sck), .companion_din(mosi), .companion_dout(miso), .companion_intn(),
    .flash_cs(fcs), .flash_ck(fck), .flash_si(fsi), .flash_so(fso), .tmds_d_p(), .tmds_d_n(), .tmds_clk_p(), .tmds_clk_n());
  chip f(fcs, fck, fsi, fso);
  integer errs = 0, i, k; reg [7:0] r; reg [31:0] c, e; reg [7:0] b [0:300];
  function [31:0] crc8(input [31:0] x, input [7:0] y); integer j; begin crc8 = x ^ y; for(j = 0; j < 8; j = j + 1) crc8 = crc8[0] ? (crc8 >> 1) ^ 32'hedb88320 : crc8 >> 1; end endfunction
  task tx(input [7:0] v); integer j; begin for(j = 7; j >= 0; j = j - 1) begin sck = 1; mosi = v[j]; #25 sck = 0; r[j] = miso; #25; end #200; end endtask
  task on; begin ss = 0; #100; end endtask
  task off; begin #50 ss = 1; #200; end endtask
  task ok(input cond, input [8*50:1] what); begin if(!cond) begin errs = errs + 1; $display("FAILED: %0s", what); end end endtask
  // sends command c with len body bytes from b, then the checksum (xor wrong)
  task send(input [7:0] cmd, input integer len, input [31:0] wrong); begin
    c = 32'hffffffff; on; tx(8'h42); tx(cmd); for(i = 0; i < len; i = i + 1) begin c = crc8(c, b[i]); tx(b[i]); end
    c = ~c ^ wrong; tx(c[31:24]); tx(c[23:16]); tx(c[15:8]); tx(c[7:0]); off; end endtask
  task status(output [7:0] res, output [31:0] sum); begin on; tx(8'h42); tx(1); tx(0); tx(0); res = r; tx(0); sum[31:24] = r; tx(0); sum[23:16] = r; tx(0); sum[15:8] = r; tx(0); sum[7:0] = r; off; end endtask
  reg [7:0] res; reg [31:0] sum;
  task finish(input [7:0] want, input [8*50:1] what); begin res = 1; for(k = 0; k < 2000 && res == 1; k = k + 1) status(res, sum); if(res != want) begin errs = errs + 1; $display("FAILED: %0s: result %0d, not %0d", what, res, want); end end endtask
  task ad(input [23:0] a); begin b[0] = a[23:16]; b[1] = a[15:8]; b[2] = a[7:0]; end endtask
  task fill(input integer s); begin for(i = 0; i < 256; i = i + 1) b[3 + i] = i * 7 + s; end endtask
  initial begin
    for(k = 0; k < 128; k = k + 1) if(k == 0 || k == 8 || k == 9 || k == 18 || k == 22 || k == 23 || k == 24)     // the blocks looked at
      for(i = k << 16; i < (k + 1) << 16; i = i + 1) f.m[i] = i ^ (i >> 8) ^ 8'h5a;
    #30000;
    on; tx(0); tx(0); tx(0); tx(0); ok(r == 8'h5c, "status 5c"); tx(0); ok(r == 8'h42, "status 42"); tx(0); tx(0); tx(0); ok(r == 8'hc0, "id"); off;
    on; tx(8'h42); tx(0); tx(0); tx(0); ok(r == "R", "info R"); tx(0); ok(r == 1, "version"); tx(0); ok(r == 0, "not staying"); tx(0); ok(r == 8'h0b, "jedec 1"); tx(0); ok(r == 8'h40, "jedec 2"); tx(0); ok(r == 8'h17, "jedec 3"); tx(0); ok(r == 9, "protected"); off;
    on; tx(8'h42); tx(2); tx(8'h5a); off;
    // a range's checksum
    ad(24'h123456); b[3] = 0; b[4] = 1; b[5] = 8'h03; send(5, 6, 0); finish(0, "crc");
    e = 32'hffffffff; for(i = 0; i < 24'h103; i = i + 1) e = crc8(e, f.m[24'h123456 + i]); ok(sum == ~e, "crc value");
    // refused: own area, last page before its end, outside the chip, wrong checksum, not aligned
    ad(0); send(3, 3, 0); finish(2, "erase 0"); ad(24'h080000); send(3, 3, 0); finish(2, "erase own last block");
    ad(24'h08ff00); fill(1); send(4, 259, 0); finish(2, "write own last page"); ad(24'h900000); send(3, 3, 0); finish(2, "erase outside");
    ad(24'h170000); send(3, 3, 32'h1); finish(3, "erase, bad checksum"); ad(24'h170000); fill(1); send(4, 259, 32'h80000000); finish(3, "write, bad checksum");
    ad(24'h178000); send(3, 3, 0); finish(4, "erase not aligned"); ad(24'h170010); fill(1); send(4, 259, 0); finish(4, "write not aligned");
    ad(24'h7fff00); b[3] = 0; b[4] = 1; b[5] = 1; send(5, 6, 0); finish(2, "crc over the end");
    ok(f.m[0] == 8'h5a && f.m[24'h08ff00] == (8'h00 ^ 8'hff ^ 8'h5a) && f.m[24'h170000] == 8'h5a, "refused commands changed something");
    // a write cut off in the middle (Pico gone), then a good erase and writes
    on; tx(8'h42); tx(4); tx(8'h17); tx(0); tx(0); tx(1); tx(2); off;
    ad(24'h170000); send(3, 3, 0); status(res, sum); ok(res == 1, "busy after erase");
    ad(24'h180000); send(3, 3, 0);                                         // while busy: ignored
    finish(0, "erase"); ok(f.m[24'h170000] == 8'hff && f.m[24'h17ffff] == 8'hff, "erased"); ok(f.m[24'h16ffff] != 8'hff && f.m[24'h180000] == (8'h00 ^ 8'h5a), "neighbours");
    ad(24'h170000); fill(5); send(4, 259, 0); finish(0, "write 1"); ad(24'h170100); fill(99); send(4, 259, 0); finish(0, "write 2");
    for(i = 0; i < 256; i = i + 1) if(f.m[24'h170000 + i] != ((i * 7 + 5) & 255) || f.m[24'h170100 + i] != ((i * 7 + 99) & 255)) begin errs = errs + 1; if(errs < 9) $display("page byte %0d wrong", i); end
    ad(24'h090000); send(3, 3, 0); finish(0, "erase first allowed block"); ok(f.m[24'h08ffff] != 8'hff && f.m[24'h090000] == 8'hff, "edge of own area");
    // text
    on; tx(8'h42); tx(6); tx(0); tx(8'h41); tx("H"); tx("i"); off; ok(dut.text[65] == "H" && dut.text[66] == "i" && dut.text[67] == 8'h20, "text");
    // stays although the time is long over; an erase that never ends
    ok(rn == 1, "stays"); #3000000 ok(rn == 1, "still stays");
    f.hang = 1; ad(24'h200000); send(3, 3, 0); finish(5, "timeout"); f.busy_until = 0;
    on; tx(0); tx(4); tx("G"); tx(8'ha4); off; ok(rn == 1, "wrong value"); on; tx(0); tx(4); tx("M"); tx(8'ha5); off; ok(rn == 1, "other id");
    on; tx(0); tx(4); tx("G"); tx(8'ha5); off; #1000 ok(rn == 0, "hands over");
    ok(f.bad == 0, "chip complained"); 
    if(errs == 0) $display("PASS"); else $display("%0d errors", errs);
    $finish;
  end
endmodule
module tb_alone;                                                           // no Pico: goes on by itself
  reg clk = 0; always #18.5185 clk = ~clk; wire rn;
  rescue #(.GO_BIT(10)) dut(.sys_clk(clk), .reconfig_n(rn), .led(), .companion_ss(1'b1), .companion_clk(1'b0), .companion_din(1'b0), .companion_dout(), .companion_intn(),
    .flash_cs(), .flash_ck(), .flash_si(), .flash_so(1'b1), .tmds_d_p(), .tmds_d_n(), .tmds_clk_p(), .tmds_clk_n());
  initial begin #30000 if(rn !== 1) $display("FAILED: too early"); #20000 if(rn !== 0) $display("FAILED: doesn't go on"); else $display("ALONE PASS"); $finish; end
endmodule
