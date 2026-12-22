-- sd_card_model.vhd: an SDHC card for the simulation. As a real one: CMD0 with DAT3 low puts it in SPI mode, where it
-- stays (here: it never answers again). It checks CRC7 and CRC16 of what it gets.
-- It starts as NanoMig leaves it: selected, four data lines.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
use std.env.all;

entity sd_card_model is
    port (
        present  : in    std_logic := '1';
        id       : in    integer := 1;                 -- another number = another card
        bad_read : in    integer := 0;                 -- when it changes: the next read has a bad CRC
        bad_write: in    integer := 0;                 -- when it changes: the next two writes are refused
        v1       : in    boolean := false;             -- an old card: no CMD8, byte addresses
        clk      : in    std_logic;
        cmd      : inout std_logic;
        dat0     : inout std_logic;
        dat3     : in    std_logic;
        inits    : out   integer := 0;
        in_spi   : out   boolean := false;
        reads, writes : out integer := 0
    );
end entity;

architecture sim of sd_card_model is
    type mem_t is array (0 to 8 * 512 - 1) of std_logic_vector(7 downto 0);   -- lba mod 8
    signal c_out : std_logic := 'Z';
    signal d_out : std_logic := 'Z';
    signal wr_go, rd_go : integer := 0;
    signal wr_bad : boolean := false;
    signal x_lba : integer := 0;
    signal d_busy : boolean := false;
    signal spi : boolean := false;
    signal plugged : integer := 0;

    function crc7(v : std_logic_vector) return std_logic_vector is
        variable c : std_logic_vector(6 downto 0) := (others => '0');
        variable f : std_logic;
    begin
        for i in v'range loop
            f := c(6) xor v(i);
            c := c(5 downto 3) & (c(2) xor f) & c(1 downto 0) & f;
        end loop;
        return c;
    end function;
    function n16(c : std_logic_vector(15 downto 0); b : std_logic) return std_logic_vector is
        variable f : std_logic;
    begin
        f := c(15) xor b;
        return c(14 downto 12) & (c(11) xor f) & c(10 downto 5) & (c(4) xor f) & c(3 downto 0) & f;
    end function;
begin
    cmd    <= c_out;
    dat0   <= d_out;
    in_spi <= spi;

    plugged <= plugged + 1 when rising_edge(present);

    commands : process
        variable seen_plug : integer := 0;
        variable fresh : boolean := false;     -- just put in: it may have come in the middle of a command
        variable f    : std_logic_vector(47 downto 0);
        variable idx  : integer;
        variable arg  : std_logic_vector(31 downto 0);
        variable app  : boolean := false;
        variable busyn: integer := 3;
        variable st   : integer := 4;      -- 0 idle, 1 ready, 2 ident, 3 stby, 4 tran
        variable cidv : std_logic_vector(127 downto 0);

        procedure send(v : std_logic_vector) is
        begin
            for i in 1 to 5 loop wait until falling_edge(clk); end loop;
            for i in v'range loop
                c_out <= v(i) after 12 ns; wait until falling_edge(clk);
            end loop;
            c_out <= 'Z' after 12 ns;
        end procedure;
        procedure r1(status : std_logic_vector(31 downto 0)) is
            variable v : std_logic_vector(39 downto 0);
        begin
            v := "00" & std_logic_vector(to_unsigned(idx, 6)) & status;
            send(v & crc7(v) & '1');
        end procedure;
    begin
        wait until rising_edge(clk) and to_x01(cmd) = '0' and present = '1';
        f := (others => '0');
        for i in 46 downto 0 loop wait until rising_edge(clk); f(i) := to_x01(cmd); end loop;
        idx := to_integer(unsigned(f(45 downto 40)));
        if plugged /= seen_plug then seen_plug := plugged; fresh := true; st := 0; end if;
        arg := f(39 downto 8);
        if spi or present = '0' then
            null;
        elsif fresh and (f(46) /= '1' or f(0) /= '1' or f(7 downto 1) /= crc7(f(47 downto 8)) or idx /= 0) then
            null;
        elsif f(46) /= '1' or f(0) /= '1' or f(7 downto 1) /= crc7(f(47 downto 8)) then
            report "card: bad command frame " & to_hstring(f) severity failure;
        elsif idx = 0 then
            assert to_x01(dat3) = '1' report "card: CMD0 with DAT3 low, now in SPI mode" severity warning;
            if to_x01(dat3) /= '1' then spi <= true; end if;
            fresh := false; st := 0; busyn := 3; inits <= inits + 1;
        elsif idx = 8 then
            if not v1 then r1(x"000001AA"); end if;
        elsif idx = 55 then
            assert (st = 0 and arg = x"00000000") report "card: CMD55 in state " & integer'image(st) severity failure;
            r1(x"00000120");
        elsif idx = 41 then
            assert app report "card: ACMD41 without CMD55" severity failure;
            assert v1 or arg(30) = '1' report "card: no HCS" severity failure;
            if busyn > 0 then busyn := busyn - 1; send("00111111" & x"00FF8000" & x"FF");
            else
                st := 1;
                if v1 then send("00111111" & x"80FF8000" & x"FF"); else send("00111111" & x"C0FF8000" & x"FF"); end if;
            end if;
        elsif idx = 2 and st = 1 then
            cidv := x"03534453553634" & std_logic_vector(to_unsigned(id, 8)) & x"8012345678017A" & x"01";
            cidv(7 downto 1) := crc7(cidv(127 downto 8));
            st := 2;
            send("00111111" & cidv);
        elsif idx = 3 and st = 2 then
            st := 3; r1(x"AAAA0520");
        elsif idx = 7 and st = 3 then
            assert arg(31 downto 16) = x"AAAA" report "card: wrong RCA" severity failure;
            st := 4; r1(x"00000700");
        elsif idx = 16 and st = 4 then
            r1(x"00000900");
        elsif (idx = 17 or idx = 24) and st = 4 then
            assert not d_busy report "card: command while data runs" severity failure;
            if v1 then
                assert arg(8 downto 0) = "000000000" report "card: not a byte address" severity failure;
                x_lba <= to_integer(unsigned(arg(30 downto 9)));
            else x_lba <= to_integer(unsigned(arg(30 downto 0))); end if;
            if idx = 17 then rd_go <= rd_go + 1; else null; end if;    -- the data starts during the reply
            r1(x"00000900");
            if idx = 24 then wr_go <= wr_go + 1; end if;
        else
            report "card: command " & integer'image(idx) & " in state " & integer'image(st) severity failure;
        end if;
        app := idx = 55;
    end process;

    data : process
        variable mem : mem_t;
        variable rg, wg, br, bw, badw : integer := 0;
        variable c  : std_logic_vector(15 downto 0);
        variable b  : std_logic_vector(7 downto 0);
        variable r  : std_logic_vector(15 downto 0);
        procedure bit_out(v : std_logic) is
        begin
            d_out <= v after 12 ns; wait until falling_edge(clk);
        end procedure;
    begin
        br := bad_read; bw := bad_write;
        for i in mem'range loop mem(i) := std_logic_vector(to_unsigned(((i / 512) * 7 + i mod 512 + (i mod 512) / 256 * 3) mod 256, 8)); end loop;
        loop
            wait on rd_go, wr_go;
            if rd_go /= rg then
                rg := rd_go; reads <= reads + 1; d_busy <= true;
                for i in 1 to 20 loop wait until falling_edge(clk); end loop;     -- still inside the reply
                c := (others => '0');
                bit_out('0');
                for i in 0 to 511 loop
                    b := mem((x_lba mod 8) * 512 + i);
                    for k in 7 downto 0 loop bit_out(b(k)); c := n16(c, b(k)); end loop;
                end loop;
                if bad_read /= br then br := bad_read; c := not c; end if;
                for k in 15 downto 0 loop bit_out(c(k)); end loop;
                bit_out('1');
                d_out <= 'Z' after 12 ns;
                d_busy <= false;
            end if;
            if wr_go /= wg then
                wg := wr_go; writes <= writes + 1; d_busy <= true;
                wait until rising_edge(clk) and to_x01(dat0) = '0';
                c := (others => '0');
                if bad_write /= bw then bw := bad_write; badw := 2; end if;
                for i in 0 to 511 loop
                    for k in 7 downto 0 loop
                        wait until rising_edge(clk); b(k) := to_x01(dat0); c := n16(c, b(k));
                    end loop;
                    if badw = 0 then mem((x_lba mod 8) * 512 + i) := b; end if;
                end loop;
                for k in 15 downto 0 loop wait until rising_edge(clk); r(k) := to_x01(dat0); end loop;
                assert r = c report "card: bad CRC16 " & to_hstring(r) & " not " & to_hstring(c) severity failure;
                wait until rising_edge(clk);
                assert to_x01(dat0) = '1' report "card: no stop bit" severity failure;
                wait until falling_edge(clk); wait until falling_edge(clk);
                bit_out('0');
                if badw > 0 then badw := badw - 1; bit_out('1'); bit_out('0'); bit_out('1');
                else bit_out('0'); bit_out('1'); bit_out('0'); end if;
                bit_out('1');
                d_out <= '0' after 12 ns;
                for i in 1 to 3000 loop wait until falling_edge(clk); end loop;
                d_out <= 'Z' after 12 ns;
                d_busy <= false;
            end if;
        end loop;
    end process;
end architecture;
