// rescue.v: the rescue core, at flash address 0 (docs/rescue.md). It runs at every power-on, goes on to the first machine unless the
// Pico says "stay", and is the only core that writes the flash. No block RAM: the bitstream then fits in 576 KB.
module rescue #(
  parameter [23:0] PROTECT_END = 24'h090000,     // its own area: never erased or written
  parameter GO_BIT = 26,                         // without "stay" it hands over after 2^26 clocks (2.5 s)
  parameter SLOW = 27                            // an erase or write that isn't done after 2^27 clocks (5 s) has failed
) (
  input        sys_clk,                          // 27 MHz crystal
  output       reconfig_n,
  output [5:0] led,
  input        companion_ss, companion_clk, companion_din,
  output reg   companion_dout,
  output       companion_intn,
  output       flash_cs, flash_ck, flash_si,
  input        flash_so,
  output [2:0] tmds_d_p, tmds_d_n,
  output       tmds_clk_p, tmds_clk_n
);

// ---- the Pico's SPI, mode 1, as in acorn-tango's acorn_spi_slave.vhd: first byte the target, second the command ----
reg [2:0] bitn = 0; reg [6:0] sr = 0; reg [7:0] rx = 0; reg rdy = 0; reg [1:0] cnt = 0, idx = 0;
always @(negedge companion_clk or posedge companion_ss)
  if(companion_ss) begin bitn <= 0; cnt <= 0; end
  else begin
    bitn <= bitn + 1'd1; sr <= {sr[5:0], companion_din};
    if(bitn == 7) begin rx <= {sr, companion_din}; idx <= cnt; rdy <= 1; if(cnt != 3) cnt <= cnt + 1'd1; end
    if(bitn == 3) rdy <= 0;
  end
reg [2:0] rs = 0; reg [7:0] target = 8'hff, d = 0; reg stb = 0, first = 0;
always @(posedge sys_clk) begin
  rs <= {rs[1:0], rdy}; stb <= 0;
  if(rs[2:1] == 2'b01) begin
    if(idx == 0) target <= rx; else begin stb <= 1; first <= idx == 1; d <= rx; end
  end
end
reg [7:0] reply = 0;
always @(posedge companion_clk or posedge companion_ss)
  if(companion_ss) companion_dout <= 0; else companion_dout <= reply[3'd7 - bitn];
assign companion_intn = 1'b1;

function [31:0] crc8(input [31:0] c, input [7:0] b); integer i; begin
  crc8 = c ^ {24'd0, b}; for(i = 0; i < 8; i = i + 1) crc8 = crc8[0] ? (crc8 >> 1) ^ 32'hedb88320 : crc8 >> 1; end endfunction

// ---- commands. Target 0 as every core: status (0) and set value (4), "G" = 0xA5: load the next core. Target 0x42, ours:
//   0 info   -> 'R' version flags(stay) JEDEC(3) end of the protected area(3)
//   1 status -> result, CRC (4, high byte first). Result: 0 done, 1 busy, 2 own area or outside the chip, 3 checksum, 4 not aligned, 5 timeout
//   2 stay: 0x5A          6 text: position (2), characters
//   3 erase 64 KB: address (3), CRC-32 of these three bytes (4)
//   4 write 256 bytes: address (3), data (256), CRC-32 of address and data (4)
//   5 CRC-32 of a range: address (3), length (3), CRC-32 of these six bytes (4)
// Numbers high byte first. A reply comes one byte after the byte that asks for it.
reg [7:0] cmd = 0; reg [8:0] n = 0; reg [31:0] mcrc = 0, want = 0; reg [23:0] addr = 0, len = 0;
reg stay = 0, go = 0, shown = 0, start = 0; reg [2:0] op = 0; reg [7:0] result = 0; reg [1:0] step = 0;
reg fin = 0, late = 0; reg [23:0] jedec = 0; reg [31:0] crc = 0;
wire busy = result == 1;
wire ours = stb && target == 8'h42 && !first;
wire [8:0] body = cmd == 3 ? 9'd3 : cmd == 4 ? 9'd259 : 9'd6;       // bytes before the checksum
wire last = n == body + 9'd3;
wire [31:0] got = {want[23:0], d};
wire [24:0] stop = {1'b0, addr} + {1'b0, len};
(* syn_ramstyle = "distributed_ram" *) reg [7:0] page [0:255];
reg [7:0] page_a = 0, page_q = 0;
always @(posedge sys_clk) begin
  page_q <= page[page_a];
  if(ours && cmd == 4 && n >= 3 && n < 259 && !busy) page[n[7:0] - 8'd3] <= d;
end
always @(posedge sys_clk) begin
  start <= 0;
  if(fin) result <= late ? 8'd5 : 8'd0;
  if(stb && first) begin cmd <= d; n <= 0; mcrc <= 32'hffffffff; end
  else if(stb && n != 9'h1ff) n <= n + 1'd1;
  if(stb && target == 0) begin
    if(first) step <= d == 4 ? 2'd1 : 2'd0;
    else begin
      step <= step == 1 && d == "G" ? 2'd2 : 2'd0;
      if(step == 2 && d == 8'ha5 && !busy) go <= 1;
    end
  end
  if(ours) case(cmd)
    2: if(n == 0 && d == 8'h5a) stay <= 1;
    6: shown <= 1;
    3, 4, 5: if(!busy) begin
      if(n < body) mcrc <= crc8(mcrc, d); else want <= got;
      if(n < 3) addr <= {addr[15:0], d};
      else if(cmd == 5 && n < 6) len <= {len[15:0], d};
      if(last) begin
        op <= cmd[2:0];
        if(got != ~mcrc) result <= 3;
        else if(cmd == 5 ? stop > 25'h800000 : (addr < PROTECT_END || addr[23])) result <= 2;
        else if(cmd == 3 && addr[15:0] != 0 || cmd == 4 && addr[7:0] != 0) result <= 4;
        else begin result <= 1; start <= 1; end
      end
    end
    default: ;
  endcase
  if(!stay && !busy && count[GO_BIT]) go <= 1;
end
always @(posedge sys_clk) if(stb) begin
  reply <= 0;
  if(target == 0) begin
    if(!first && cmd == 0) case(n) 0: reply <= 8'h5c; 1: reply <= 8'h42; 4: reply <= 8'hc0; default: ; endcase
  end else if(target == 8'h42 && !first) case(cmd)
    0: case(n) 0: reply <= "R"; 1: reply <= 8'd1; 2: reply <= {7'd0, stay}; 3: reply <= jedec[23:16]; 4: reply <= jedec[15:8]; 5: reply <= jedec[7:0];
         6: reply <= PROTECT_END[23:16]; 7: reply <= PROTECT_END[15:8]; 8: reply <= PROTECT_END[7:0]; default: ; endcase
    1: case(n) 0: reply <= result; 1: reply <= crc[31:24]; 2: reply <= crc[23:16]; 3: reply <= crc[15:8]; 4: reply <= crc[7:0]; default: ; endcase
    default: ;
  endcase
end
reg [GO_BIT:0] count = 0;
always @(posedge sys_clk) if(!count[GO_BIT]) count <= count + 1'd1;
assign reconfig_n = ~go;
assign led = ~{stay, busy, result[2:0], shown};

// ---- the flash chip: SPI mode 0, 13.5 MHz ----
localparam S_WAKE=0, S_WAKE2=1, S_ID=2, S_ID2=3, S_IDLE=4, S_WREN=5, S_CMD=6, S_DATA=7, S_NEXT=8, S_POLL=9, S_POLL2=10, S_READ=11, S_CRC=12, S_SHIFT=13, S_GAP=14, S_FETCH=15;
reg [3:0] st = S_WAKE, after = 0; reg [31:0] out = 32'hffffffff; reg [5:0] bits = 0; reg ck = 0, cs = 1; reg [23:0] in = 0; reg [23:0] left = 0;
reg [4:0] gap = 0; reg [SLOW:0] slow = 0;
assign flash_cs = cs; assign flash_ck = ck; assign flash_si = out[31];
always @(posedge sys_clk) begin
  fin <= 0; slow <= st == S_CMD ? {(SLOW+1){1'b0}} : slow + !slow[SLOW];
  case(st)
    // another core may have left the chip in its continuous read mode, where it takes no commands: ones end it
    S_WAKE:  begin cs <= 0; out <= 32'hffffffff; bits <= 32; after <= S_WAKE2; st <= S_SHIFT; end
    S_WAKE2: begin cs <= 1; gap <= 0; after <= S_ID; st <= S_GAP; end
    S_ID:    begin cs <= 0; out <= 32'h9f000000; bits <= 32; after <= S_ID2; st <= S_SHIFT; end
    S_ID2:   begin cs <= 1; jedec <= in; st <= S_IDLE; end
    S_IDLE:  if(start) begin
               crc <= 32'hffffffff; left <= op == 5 ? len : 24'd256; page_a <= 0; late <= 0; st <= op == 5 ? S_CMD : S_WREN; end
    S_WREN:  begin cs <= 0; out <= 32'h06ffffff; bits <= 8; after <= S_FETCH; st <= S_SHIFT; end
    S_FETCH: begin cs <= 1; gap <= 0; after <= S_CMD; st <= S_GAP; end
    S_CMD:   begin cs <= 0; out <= {op == 3 ? 8'hd8 : op == 4 ? 8'h02 : 8'h03, addr}; bits <= 32; after <= op == 3 ? S_NEXT : op == 4 ? S_DATA : S_READ; st <= S_SHIFT; end
    S_DATA:  if(left == 0) st <= S_NEXT;
             else begin out <= {page_q, 24'd0}; bits <= 8; page_a <= page_a + 1'd1; left <= left - 1'd1; after <= S_DATA; st <= S_SHIFT; end
    S_READ:  if(left == 0) begin cs <= 1; crc <= ~crc; fin <= 1; st <= S_IDLE; end
             else begin out <= 0; bits <= 8; left <= left - 1'd1; after <= S_CRC; st <= S_SHIFT; end
    S_CRC:   begin crc <= crc8(crc, in[7:0]); st <= S_READ; end
    S_NEXT:  begin cs <= 1; gap <= 0; after <= S_POLL; st <= S_GAP; end
    S_POLL:  begin cs <= 0; out <= 32'h05000000; bits <= 16; after <= S_POLL2; st <= S_SHIFT; end
    S_POLL2: begin cs <= 1; gap <= 0; after <= S_POLL; if(!in[0] || slow[SLOW]) begin late <= in[0]; fin <= 1; st <= S_IDLE; end else st <= S_GAP; end
    S_SHIFT: begin ck <= ~ck;
               if(!ck) in <= {in[22:0], flash_so};
               else begin out <= {out[30:0], 1'b1}; bits <= bits - 1'd1; if(bits == 1) st <= after; end end
    S_GAP:   begin gap <= gap + 1'd1; if(&gap) st <= after; end
  endcase
end

// ---- the screen: 720 x 480 DVI, 45 x 30 characters. Dark until there is something to show ----
wire [7:0] ch; wire [10:0] text_a; reg [10:0] ta = 0;
(* syn_ramstyle = "distributed_ram" *) reg [6:0] text [0:2047];
initial $readmemh("blank.hex", text);              // 2048 spaces
always @(posedge sys_clk) if(ours && cmd == 6) begin
  if(n < 2) ta <= {ta[2:0], d}; else begin text[ta] <= d[6:0]; ta <= ta + 1'd1; end
end
`ifndef SIM
wire clk135, clk27, lock;
rPLL #(.FCLKIN("27"), .DEVICE("GW2AR-18C"), .IDIV_SEL(0), .FBDIV_SEL(4), .ODIV_SEL(4)) pll (.CLKIN(sys_clk), .CLKOUT(clk135), .LOCK(lock),
  .CLKOUTP(), .CLKOUTD(), .CLKOUTD3(), .RESET(1'b0), .RESET_P(1'b0), .CLKFB(1'b0), .FBDSEL(6'd0), .IDSEL(6'd0), .ODSEL(6'd0), .PSDA(4'd0), .DUTYDA(4'd0), .FDLY(4'd0));
CLKDIV #(.DIV_MODE("5"), .GSREN("false")) div (.HCLKIN(clk135), .RESETN(lock), .CALIB(1'b0), .CLKOUT(clk27));
wire [2:0] rgb; wire hs, vs, de;
screen scr(clk27, text_a, ch[6:0], rgb, hs, vs, de);
reg [6:0] chq; always @(posedge clk27) chq <= text[text_a];
assign ch = {1'b0, chq};
wire [9:0] tb, tg, tr;
tmds eb(clk27, rgb[0] ? 8'hff : 8'h60, {vs, hs}, de, tb);
tmds eg(clk27, rgb[0] ? 8'hff : 8'h10, 2'b00, de, tg);
tmds er(clk27, rgb[0] ? 8'hff : 8'h10, 2'b00, de, tr);
reg [1:0] on = 0; always @(posedge clk27) on <= {on[0], shown};
wire [3:0] q; wire [39:0] w = on[1] ? {10'b0000011111, tr, tg, tb} : 40'd0;
genvar g;
generate for(g = 0; g < 4; g = g + 1) begin : ser
  OSER10 #(.GSREN("false"), .LSREN("true")) o (.Q(q[g]), .D0(w[g*10]), .D1(w[g*10+1]), .D2(w[g*10+2]), .D3(w[g*10+3]), .D4(w[g*10+4]),
    .D5(w[g*10+5]), .D6(w[g*10+6]), .D7(w[g*10+7]), .D8(w[g*10+8]), .D9(w[g*10+9]), .PCLK(clk27), .FCLK(clk135), .RESET(~lock));
end endgenerate
ELVDS_OBUF b0(.I(q[0]), .O(tmds_d_p[0]), .OB(tmds_d_n[0])), b1(.I(q[1]), .O(tmds_d_p[1]), .OB(tmds_d_n[1])),
           b2(.I(q[2]), .O(tmds_d_p[2]), .OB(tmds_d_n[2])), bc(.I(q[3]), .O(tmds_clk_p), .OB(tmds_clk_n));
`endif
endmodule

// 45 x 30 characters of 8 x 8, doubled. text_a: row and column; ch is there one clock later
module screen (input clk, output [10:0] text_a, input [6:0] ch, output [2:0] rgb, output hs, vs, de);
reg [9:0] x = 0, y = 0;
always @(posedge clk) if(x == 857) begin x <= 0; y <= y == 524 ? 10'd0 : y + 1'd1; end else x <= x + 1'd1;
assign text_a = {y[8:4], x[9:4]};
(* syn_romstyle = "distributed_rom" *) reg [7:0] font [0:1023];
initial $readmemh("font8x8.hex", font);
reg [7:0] glyph = 0; reg [2:0] x1 = 0, x2 = 0; reg [1:0] h = 3, v = 3, e = 0;
always @(posedge clk) begin
  x1 <= x[3:1]; x2 <= x1; glyph <= font[{ch, y[3:1]}];
  h <= {h[0], ~(x >= 736 && x < 798)}; v <= {v[0], ~(y >= 489 && y < 495)}; e <= {e[0], x < 720 && y < 480};
end
assign rgb = {3{glyph[3'd7 - x2]}}; assign hs = h[1]; assign vs = v[1]; assign de = e[1];
endmodule
