// rescue_probe.v: a stand-in for the rescue core, to measure how big its bitstream is (docs/flash-layout.md, item 1).
// NOT the rescue core: never simulated, never run on a board. It has the parts the real one needs (docs/usb-stick-updates.md in
// acorn-tango, section 6), so that its size is realistic: the Pico's SPI link, a flash reader/writer that refuses its own
// area, a CRC, a text screen on HDMI (DVI, 720x480) and the hand-over to the next core. No SDRAM.
// NOBSRAM: its memories in logic instead of block RAM (a bitstream with block RAM in it is 330 KB bigger, uncompressed).
// REGS: no memories at all: a 16-byte buffer, 128 characters of text in registers, a 128-character font in logic.
// MINIMAL: only a counter, a LED and the hand-over (the smallest a core can be).
`define PAGE 8
`define TEXT 11
`define FONT 11
`ifdef REGS
  `define RAMSTYLE (* syn_ramstyle = "registers", syn_romstyle = "logic" *)
  `undef PAGE
  `undef TEXT
  `undef FONT
  `define PAGE 4
  `define TEXT 7
  `define FONT 10
`elsif NOBSRAM
  `define RAMSTYLE (* syn_ramstyle = "distributed_ram", syn_romstyle = "distributed_rom" *)
`else
  `define RAMSTYLE
`endif
module rescue_probe (
  input        sys_clk,          // 27 MHz crystal, not the clock chip
  output       reconfig_n,
  output [5:0] led,
`ifndef MINIMAL
  input        companion_ss, companion_clk, companion_din,
  output       companion_dout, companion_intn,
  output       flash_cs, flash_ck, flash_si,
  input        flash_so,
  output [2:0] tmds_d_p, tmds_d_n,
  output       tmds_clk_p, tmds_clk_n,
`endif
  input        btn1_pin
);

reg [27:0] count = 0;
always @(posedge sys_clk) count <= count + 1'd1;

`ifdef MINIMAL
reg go = 0;
`ifdef PASS       // the stand-in at flash address 0 until there is a rescue core: hands over after 10 ms
always @(posedge sys_clk) if(count[18]) go <= 1;
`else
always @(posedge sys_clk) if(count[27] | btn1_pin) go <= 1;
`endif
assign reconfig_n = ~go;
assign led = ~count[27:22];
`else

parameter [23:0] PROTECT_END = 24'h020000;     // never erase or write below this

// ---- SPI from the Pico: command byte, then data ----
reg [2:0] bitn; reg [7:0] sr, rx, txsr; reg rx_t = 0, first_n = 0, rx_first;
wire [7:0] tx;
always @(negedge companion_clk or posedge companion_ss)
  if(companion_ss) begin bitn <= 0; first_n <= 0; end
  else begin
    bitn <= bitn + 1'd1; sr <= {sr[6:0], companion_din};
    if(bitn == 7) begin rx <= {sr[6:0], companion_din}; rx_first <= ~first_n; first_n <= 1; rx_t <= ~rx_t; end
  end
always @(posedge companion_clk) txsr <= bitn == 0 ? tx : {txsr[6:0], 1'b0};
assign companion_dout = txsr[7];
reg [2:0] ts; reg stb, stb_first; reg [7:0] stb_d;
always @(posedge sys_clk) begin
  ts <= {ts[1:0], rx_t}; stb <= ts[2] ^ ts[1]; stb_first <= rx_first; stb_d <= rx;
end

// ---- commands: 0 status, 1 address, 2 fill the page buffer, 3 erase 64K, 4 write page, 5 CRC of a range, 6 text, 7 hand over ----
reg [7:0] cmd; reg [9:0] n; reg [23:0] addr; reg [23:0] len; reg [31:0] crc; reg go = 0, start = 0; reg [2:0] op;
`RAMSTYLE reg [7:0] page [0:(1<<`PAGE)-1]; reg [7:0] page_q; reg [7:0] page_a; reg [23:0] jedec; reg refused = 0, busy;
always @(posedge sys_clk) begin
  start <= 0;
  if(stb) begin
    if(stb_first) begin cmd <= stb_d; n <= 0; end
    else begin
      n <= n + 1'd1;
      case(cmd)
        1: if(n < 3) addr <= {addr[15:0], stb_d}; else if(n < 6) len <= {len[15:0], stb_d};
        2: page[n[`PAGE-1:0]] <= stb_d;
        3, 4, 5: if(n == 0 && stb_d == 8'ha5 && !busy) begin
             refused <= cmd != 5 && addr < PROTECT_END;
             if(cmd == 5 || addr >= PROTECT_END) begin op <= cmd[2:0]; start <= 1; end
           end
        7: if(stb_d == 8'h5a && !busy) go <= 1;
        default: ;
      endcase
    end
  end
  page_q <= page[page_a[`PAGE-1:0]];
end
reg [7:0] txd;
always @(posedge sys_clk) case(n[3:0])
  0: txd <= 8'h5c; 1: txd <= 8'h42; 2: txd <= {6'd0, refused, busy}; 3: txd <= 8'hb0;
  4: txd <= crc[31:24]; 5: txd <= crc[23:16]; 6: txd <= crc[15:8]; 7: txd <= crc[7:0];
  8: txd <= jedec[23:16]; 9: txd <= jedec[15:8]; 10: txd <= jedec[7:0]; default: txd <= 0;
endcase
assign tx = txd; assign companion_intn = ~(refused | busy);
assign reconfig_n = ~go; assign led = ~{count[24], busy, refused, op};

// ---- the flash: SPI at 13.5 MHz ----
reg [3:0] st = 0; reg [31:0] out; reg [5:0] bits; reg ck = 0, cs = 1; reg [7:0] in; reg [23:0] left, fa; reg [2:0] byten; reg [3:0] after;
assign flash_cs = cs; assign flash_ck = ck; assign flash_si = out[31];
function [31:0] crc8(input [31:0] c, input [7:0] d); integer i; begin
  crc8 = c ^ {24'd0, d}; for(i = 0; i < 8; i = i + 1) crc8 = crc8[0] ? (crc8 >> 1) ^ 32'hedb88320 : crc8 >> 1; end endfunction
localparam IDLE=0, SHIFT=1, WREN=2, CMD=3, DATA=4, NEXT=5, POLL=6, POLL2=7, ID=8, ID2=9, GAP=10, RD=11, CRCB=12;
reg [3:0] st_gap;
always @(posedge sys_clk) begin
  busy <= st != IDLE || start;
  case(st)
    IDLE: if(count[7:0] == 0 && jedec == 0) begin cs <= 0; out <= 32'h9f000000; bits <= 32; after <= ID; st <= SHIFT; end
          else if(start) begin fa <= addr; crc <= 32'hffffffff; left <= op == 5 ? len : 24'd256; page_a <= 0; st <= op == 5 ? CMD : WREN; end
    SHIFT: begin ck <= ~ck;
             if(!ck) in <= {in[6:0], flash_so};
             else begin out <= {out[30:0], 1'b0}; bits <= bits - 1'd1; jedec <= after == ID ? {jedec[22:0], in[0]} : jedec; if(bits == 1) st <= after; end end
    ID: begin cs <= 1; st <= IDLE; end
    WREN: begin cs <= 0; out <= 32'h06000000; bits <= 8; after <= GAP; st_gap <= CMD; st <= SHIFT; end
    GAP: begin cs <= 1; if(count[3:0] == 0) st <= st_gap; end
    CMD: begin cs <= 0; out <= {op == 3 ? 8'hd8 : op == 4 ? 8'h02 : 8'h03, fa}; bits <= 32; after <= op == 3 ? NEXT : op == 4 ? DATA : RD; st <= SHIFT; end
    DATA: if(left == 0) st <= NEXT; else begin out <= {page_q, 24'd0}; bits <= 8; page_a <= page_a + 1'd1; left <= left - 1'd1; after <= DATA; st <= SHIFT; end
    RD: if(left == 0) begin cs <= 1; st <= IDLE; end else begin out <= 0; bits <= 8; left <= left - 1'd1; after <= CRCB; st <= SHIFT; end
    CRCB: begin crc <= crc8(crc, in); st <= RD; end
    NEXT: begin cs <= 1; st_gap <= POLL; st <= GAP; end
    POLL: begin cs <= 0; out <= 32'h05000000; bits <= 16; after <= POLL2; st <= SHIFT; end
    POLL2: begin cs <= 1; st_gap <= POLL; st <= in[0] ? GAP : IDLE; end
    default: st <= IDLE;
  endcase
end

// ---- text screen: 45 x 30 characters of 8 x 8, doubled ----
wire clk135, clk27, lock;
rPLL #(.FCLKIN("27"), .DEVICE("GW2AR-18C"), .IDIV_SEL(0), .FBDIV_SEL(4), .ODIV_SEL(4)) pll (.CLKIN(sys_clk), .CLKOUT(clk135), .LOCK(lock),
  .CLKOUTP(), .CLKOUTD(), .CLKOUTD3(), .RESET(1'b0), .RESET_P(1'b0), .CLKFB(1'b0), .FBDSEL(6'd0), .IDSEL(6'd0), .ODSEL(6'd0), .PSDA(4'd0), .DUTYDA(4'd0), .FDLY(4'd0));
CLKDIV #(.DIV_MODE("5"), .GSREN("false")) div (.HCLKIN(clk135), .RESETN(lock), .CALIB(1'b0), .CLKOUT(clk27));
reg [9:0] x = 0, y = 0;
always @(posedge clk27) if(x == 857) begin x <= 0; y <= y == 524 ? 10'd0 : y + 1'd1; end else x <= x + 1'd1;
`RAMSTYLE reg [7:0] text [0:(1<<`TEXT)-1]; reg [10:0] ta; reg [7:0] ch, glyph; `RAMSTYLE reg [7:0] font [0:(1<<`FONT)-1];
initial $readmemh("font_probe.hex", font);
always @(posedge sys_clk) if(stb && !stb_first && cmd == 6) begin if(n < 2) ta <= {ta[2:0], stb_d}; else begin text[ta[`TEXT-1:0]] <= stb_d; ta <= ta + 1'd1; end end
`ifdef REGS
wire [10:0] text_a = {4'd0, y[8:7], x[9:5]};
`else
wire [10:0] text_a = {y[8:4], x[9:4]};
`endif
wire [10:0] font_a = {ch, y[3:1]};
reg [2:0] hs, vs, de; reg [3:0] x1, x2;
always @(posedge clk27) begin
  ch <= text[text_a[`TEXT-1:0]]; glyph <= font[font_a[`FONT-1:0]]; x1 <= x[3:0]; x2 <= x1;
  hs <= {hs[1:0], ~(x >= 736 && x < 798)}; vs <= {vs[1:0], ~(y >= 489 && y < 495)}; de <= {de[1:0], x < 720 && y < 480};
end
wire px = glyph[~x2[3:1]];
wire [9:0] tb, tg, tr;
tmds eb(clk27, px ? 8'hff : 8'h60, {vs[1], hs[1]}, de[1], tb);
tmds eg(clk27, px ? 8'hff : 8'h10, 2'b00, de[1], tg);
tmds er(clk27, px ? 8'hff : 8'h10, 2'b00, de[1], tr);
wire [3:0] q; wire [39:0] w = {10'b0000011111, tr, tg, tb};
genvar g;
generate for(g = 0; g < 4; g = g + 1) begin : ser
  OSER10 #(.GSREN("false"), .LSREN("true")) o (.Q(q[g]), .D0(w[g*10]), .D1(w[g*10+1]), .D2(w[g*10+2]), .D3(w[g*10+3]), .D4(w[g*10+4]),
    .D5(w[g*10+5]), .D6(w[g*10+6]), .D7(w[g*10+7]), .D8(w[g*10+8]), .D9(w[g*10+9]), .PCLK(clk27), .FCLK(clk135), .RESET(~lock));
end endgenerate
ELVDS_OBUF b0(.I(q[0]), .O(tmds_d_p[0]), .OB(tmds_d_n[0])), b1(.I(q[1]), .O(tmds_d_p[1]), .OB(tmds_d_n[1])),
           b2(.I(q[2]), .O(tmds_d_p[2]), .OB(tmds_d_n[2])), bc(.I(q[3]), .O(tmds_clk_p), .OB(tmds_clk_n));
`endif
endmodule

module tmds (input clk, input [7:0] d, input [1:0] c, input de, output reg [9:0] q);
reg signed [4:0] bias = 0;
wire [3:0] ones = d[0]+d[1]+d[2]+d[3]+d[4]+d[5]+d[6]+d[7];
wire xn = ones > 4 || (ones == 4 && !d[0]);
wire [8:0] m;
assign m[0] = d[0]; assign m[8] = ~xn;
genvar i; generate for(i = 1; i < 8; i = i + 1) begin : gm assign m[i] = m[i-1] ^ d[i] ^ xn; end endgenerate
wire signed [4:0] diff = $signed({1'b0, m[0]+m[1]+m[2]+m[3]+4'd0+m[4]+m[5]+m[6]+m[7]}) * 2 - 5'sd8;
always @(posedge clk)
  if(!de) begin bias <= 0; q <= c == 0 ? 10'b1101010100 : c == 1 ? 10'b0010101011 : c == 2 ? 10'b0101010100 : 10'b1010101011; end
  else if(bias == 0 || diff == 0) begin q <= {~m[8], m[8], m[8] ? m[7:0] : ~m[7:0]}; bias <= m[8] ? bias + diff : bias - diff; end
  else if((bias > 0) == (diff > 0)) begin q <= {1'b1, m[8], ~m[7:0]}; bias <= bias + (m[8] ? 5'sd2 : 5'sd0) - diff; end
  else begin q <= {1'b0, m[8], m[7:0]}; bias <= bias - (m[8] ? 5'sd0 : 5'sd2) + diff; end
endmodule
