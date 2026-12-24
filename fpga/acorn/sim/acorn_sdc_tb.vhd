-- acorn_sdc_tb.vhd: acorn_spi_slave + acorn_sdc against the Pico (sdc.c's byte sequences), an Acorn's SPI port with the
-- command sequences of MMFS and AtoMMC, and an SD card (sd_card_model). Run: bash fpga/acorn/sim/run.sh. Ends with PASS.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity acorn_sdc_tb is
    generic (
        CLK_HZ  : integer := 27_000_000;     -- the bridge's clock
        CORE_HZ : integer := 32_000_000;     -- the core's
        HALF    : integer := 2;              -- core clocks per half SPI clock
        LATE    : integer := 2;              -- the core takes MISO so many clocks after the rising edge (Atom: 2, others 0)
        GAP     : integer := 10;             -- core clocks between bytes
        AVR     : boolean := true            -- AtoMMC's sequences (chip select per command), else MMFS's
    );
end entity;

architecture sim of acorn_sdc_tb is
    signal clk, cclk : std_logic := '0';
    signal over      : boolean := false;
    signal ss, sck, mosi, miso : std_logic := '1';
    signal sdc_strobe, sys_strobe, hid_strobe, osd_strobe, start : std_logic;
    signal spi_data, sdc_dout : std_logic_vector(7 downto 0);
    signal own_req   : std_logic := '1';
    signal c_cs, c_sclk, c_mosi, c_miso : std_logic := '1';
    signal sd_clk, cmd_o, cmd_oe, dat_o, dat_oe : std_logic;
    signal cmd, dat0, dat3 : std_logic;
    signal present   : std_logic := '1';
    signal id, bad_read, bad_write, inits, reads, writes : integer := 1;
    signal v1, in_spi: boolean := false;
    type sec_t is array (0 to 511) of std_logic_vector(7 downto 0);

    function pat(lba, i : integer) return std_logic_vector is
    begin
        return std_logic_vector(to_unsigned(((lba mod 8) * 7 + i + i / 256 * 3) mod 256, 8));
    end function;
    function wpat(seed, i : integer) return std_logic_vector is
    begin
        return std_logic_vector(to_unsigned((i * 3 + seed + i / 256) mod 256, 8));
    end function;
begin
    clk  <= not clk after 500_000_000.0 / real(CLK_HZ) * 1 ns when not over;
    cclk <= not cclk after 500_000_000.0 / real(CORE_HZ) * 1 ns when not over;

    spi : entity work.acorn_spi_slave
        port map (clk => clk, spi_ss => ss, spi_clk => sck, spi_din => mosi, spi_dout => miso,
                  sys_strobe => sys_strobe, hid_strobe => hid_strobe, osd_strobe => osd_strobe, sdc_strobe => sdc_strobe,
                  start => start, dout => spi_data, sys_din => x"00", hid_din => x"00", sdc_din => sdc_dout);
    dut : entity work.acorn_sdc
        generic map (CLK_HZ => CLK_HZ, SIM => true)
        port map (clk => clk, data_in_strobe => sdc_strobe, data_in_start => start, data_in => spi_data,
                  data_out => sdc_dout, own_req => own_req,
                  core_clk => cclk, core_cs => c_cs, core_sclk => c_sclk, core_mosi => c_mosi, core_miso => c_miso,
                  sd_clk => sd_clk, cmd_o => cmd_o, cmd_oe => cmd_oe, cmd_i => to_x01(cmd),
                  dat_o => dat_o, dat_oe => dat_oe, dat_i => to_x01(dat0));
    cmd  <= cmd_o when cmd_oe = '1' else 'Z';
    dat0 <= dat_o when dat_oe = '1' else 'Z';
    cmd  <= 'H'; dat0 <= 'H'; dat3 <= 'H';
    card : entity work.sd_card_model
        port map (present => present, id => id, bad_read => bad_read, bad_write => bad_write, v1 => v1, clk => sd_clk,
                  cmd => cmd, dat0 => dat0, dat3 => dat3, inits => inits, in_spi => in_spi, reads => reads, writes => writes);
    clash : process(cmd, dat0)
    begin
        assert cmd /= 'X' and dat0 /= 'X' report "two drivers on a card line" severity failure;
    end process;

    main : process
        variable s   : std_logic_vector(7 downto 0);
        variable buf : sec_t;
        variable ok  : boolean;
        variable n   : integer;
        variable crc_a, crc_b : std_logic_vector(15 downto 0);

        ---- the Pico
        procedure pbyte(t : std_logic_vector(7 downto 0); r : out std_logic_vector(7 downto 0)) is
            variable v : std_logic_vector(7 downto 0);
        begin
            for i in 7 downto 0 loop
                sck <= '1'; mosi <= t(i); wait for 25 ns;
                sck <= '0'; v(i) := miso; wait for 25 ns;
            end loop;
            wait for 200 ns;
            r := v;
        end procedure;
        procedure pbegin is variable d : std_logic_vector(7 downto 0);
        begin ss <= '0'; wait for 50 ns; pbyte(x"03", d); end procedure;
        procedure pend is begin wait for 50 ns; ss <= '1'; wait for 300 ns; end procedure;
        procedure status(r : out std_logic_vector(7 downto 0)) is variable d : std_logic_vector(7 downto 0);
        begin pbegin; pbyte(x"01", d); pbyte(x"00", r); pend; end procedure;
        procedure pxfer(c : std_logic_vector(7 downto 0); lba : integer; seed : integer) is
            variable d : std_logic_vector(7 downto 0); variable k : integer := 0;
        begin
            pbegin; pbyte(c, d);
            for i in 3 downto 0 loop pbyte(std_logic_vector(to_unsigned(lba, 32)(i * 8 + 7 downto i * 8)), d); end loop;
            if c = x"05" then for i in 0 to 511 loop pbyte(wpat(seed, i), d); end loop; end if;
            loop
                pbyte(x"00", d); exit when d = x"00";
                k := k + 1; assert k < 100000 report "Pico: never finishes" severity failure;
            end loop;
            if c = x"03" then for i in 0 to 511 loop pbyte(x"00", d); buf(i) := d; end loop; end if;
            pend;
        end procedure;
        procedure pwait(want : std_logic_vector(3 downto 0)) is variable d : std_logic_vector(7 downto 0);
        begin
            for i in 0 to 3000 loop
                status(d);
                if d(7 downto 4) = want and (d(1) = '0' or own_req = '0') then return; end if;
                wait for 10 us;
            end loop;
            report "Pico: status " & to_hstring(d) & " not " & to_hstring(want) severity failure;
        end procedure;

        ---- the Acorn
        procedure clks(k : integer) is begin for i in 1 to k loop wait until rising_edge(cclk); end loop; end procedure;
        procedure x(t : std_logic_vector(7 downto 0); r : out std_logic_vector(7 downto 0)) is
            variable v : std_logic_vector(7 downto 0);
        begin
            for i in 7 downto 0 loop
                c_sclk <= '0'; c_mosi <= t(i); clks(HALF);
                if LATE = 0 then v(i) := c_miso; end if;       -- taken at the clock that raises sclk
                c_sclk <= '1';
                if LATE > 0 then clks(LATE); v(i) := c_miso; clks(HALF - LATE); else clks(HALF); end if;
            end loop;
            c_sclk <= '0'; clks(GAP);
            r := v;
        end procedure;
        procedure cmdx(c : integer; arg : std_logic_vector(31 downto 0); r : out std_logic_vector(7 downto 0)) is
            variable d : std_logic_vector(7 downto 0);
        begin
            if AVR then c_cs <= '1'; x(x"FF", d); c_cs <= '0'; end if;
            x(x"FF", d);
            x("01" & std_logic_vector(to_unsigned(c, 6)), d);
            for i in 3 downto 0 loop x(arg(i * 8 + 7 downto i * 8), d); end loop;
            x(x"95", d);
            if not AVR then x(x"FF", d); end if;              -- MMFS throws one byte away
            for i in 1 to 10 loop x(x"FF", d); exit when d(7) = '0'; end loop;
            r := d;
        end procedure;
        procedure expect(what : string; got, want : std_logic_vector(7 downto 0)) is
        begin
            assert got = want report what & ": " & to_hstring(got) & " not " & to_hstring(want) severity failure;
        end procedure;
        procedure acorn_init(good : out boolean) is variable d : std_logic_vector(7 downto 0); variable k : integer := 0;
        begin
            good := false;
            c_cs <= '1'; for i in 1 to 11 loop x(x"FF", d); end loop; c_cs <= '0';
            cmdx(0, x"00000000", d);
            if d /= x"01" then return; end if;
            cmdx(8, x"000001AA", d); expect("CMD8", d, x"01");
            x(x"FF", d); x(x"FF", d); x(x"FF", d); expect("R7", d, x"01"); x(x"FF", d); expect("R7", d, x"AA");
            loop
                cmdx(55, x"00000000", d); assert unsigned(d) <= 1 report "CMD55" severity failure;
                cmdx(41, x"40000000", d); exit when d = x"00";
                k := k + 1; assert k < 5000 report "ACMD41 for ever" severity failure;
            end loop;
            cmdx(58, x"00000000", d);
            if d /= x"00" then return; end if;
            x(x"FF", d); assert d(6) = '1' report "not SDHC" severity failure;
            x(x"FF", d); x(x"FF", d); x(x"FF", d);
            cmdx(16, x"00000200", d); expect("CMD16", d, x"00");
            good := true;
        end procedure;
        procedure rd(c, lba, len : integer; r : out std_logic_vector(7 downto 0); crc_out : out std_logic_vector(15 downto 0)) is
            variable d : std_logic_vector(7 downto 0); variable k : integer := 0; variable cr : std_logic_vector(15 downto 0);
        begin
            cmdx(c, std_logic_vector(to_unsigned(lba, 32)), d); r := d;
            if d /= x"00" then return; end if;
            loop x(x"FF", d); exit when d /= x"FF"; k := k + 1; assert k < 30000 report "no token" severity failure; end loop;
            r := d;
            if d /= x"FE" then return; end if;
            for i in 0 to len - 1 loop x(x"FF", d); buf(i) := d; end loop;
            x(x"FF", d); cr(15 downto 8) := d; x(x"FF", d); cr(7 downto 0) := d;
            crc_out := cr;
        end procedure;
        procedure wr(lba, seed : integer; r : out std_logic_vector(7 downto 0)) is
            variable d : std_logic_vector(7 downto 0); variable k : integer := 0;
        begin
            cmdx(24, std_logic_vector(to_unsigned(lba, 32)), d); r := d;
            if d /= x"00" then return; end if;
            x(x"FF", d); if not AVR then x(x"FF", d); end if; x(x"FE", d);
            for i in 0 to 511 loop x(wpat(seed, i), d); end loop;
            x(x"00", d); x(x"00", d);
            x(x"FF", d); r := d;
            loop x(x"FF", d); exit when d = x"FF"; k := k + 1; assert k < 60000 report "busy for ever" severity failure; end loop;
            assert k > 0 report "never busy" severity failure;
        end procedure;
        procedure check(lba : integer; what : string) is
        begin
            for i in 0 to 511 loop
                assert buf(i) = pat(lba, i) report what & ": byte " & integer'image(i) & " = " & to_hstring(buf(i)) & " not " &
                    to_hstring(pat(lba, i)) severity failure;
            end loop;
            report what & " OK";
        end procedure;
        procedure wcheck(seed : integer; what : string) is
        begin
            for i in 0 to 511 loop
                assert buf(i) = wpat(seed, i) report what & ": byte " & integer'image(i) & " = " & to_hstring(buf(i)) severity failure;
            end loop;
            report what & " OK";
        end procedure;
        function dcrc(b : sec_t; len : integer) return std_logic_vector is
            variable c : std_logic_vector(15 downto 0) := (others => '0'); variable f : std_logic;
        begin
            for i in 0 to len - 1 loop for k in 7 downto 0 loop
                f := c(15) xor b(i)(k);
                c := c(14 downto 12) & (c(11) xor f) & c(10 downto 5) & (c(4) xor f) & c(3 downto 0) & f;
            end loop; end loop;
            return c;
        end function;
    begin
        ss <= '1'; sck <= '0'; c_sclk <= '0'; c_cs <= '1';
        wait for 1 us;
        -- the machine is held: the Pico reads and writes
        pwait(x"8");
        pbegin; pbyte(x"01", s); pbyte(x"00", s); pbyte(x"00", s); expect("no request", s, x"00");
        pbyte(x"00", s); expect("the mark for sharing", s, x"5A"); pbyte(x"00", s); expect("after it", s, x"00"); pend;
        status(s); assert s(3 downto 2) = "11" report "type " & to_hstring(s) severity failure;
        pxfer(x"03", 5, 0); check(5, "Pico read");
        pxfer(x"05", 6, 9); status(s); assert s(0) = '0' report "write error" severity failure;
        pxfer(x"03", 6, 0); wcheck(9, "Pico write");
        -- the machine runs
        n := inits;
        own_req <= '0'; wait for 5 us;
        acorn_init(ok); assert ok report "Acorn: no card" severity failure;
        assert inits = n report "card started again for nothing" severity failure;
        rd(17, 6, 512, s, crc_a); expect("CMD17", s, x"FE"); wcheck(9, "Acorn reads what the Pico wrote");
        assert crc_a = dcrc(buf, 512) report "CRC " & to_hstring(crc_a) severity failure;
        for i in 0 to 3 loop rd(17, i, 512, s, crc_a); expect("CMD17", s, x"FE"); check(i, "Acorn read"); end loop;
        wr(3, 77, s); assert s(4 downto 0) = "00101" report "CMD24: " & to_hstring(s) severity failure;
        rd(17, 3, 512, s, crc_a); expect("CMD17", s, x"FE"); wcheck(77, "Acorn write");
        rd(10, 0, 16, s, crc_a); expect("CMD10", s, x"FE");
        assert buf(0) = x"03" and buf(7) = x"01" and crc_a = dcrc(buf, 16) report "CID" severity failure;
        cmdx(9, x"00000000", s); expect("CMD9 (not there)", s, x"04");
        -- the Pico asks while the machine runs: it gets its turn (more of it in acorn_share_tb.vhd)
        status(s); assert s(1) = '0' and s(7 downto 4) = x"8" report "not ready while running" severity failure;
        n := reads; pxfer(x"03", 1, 0); check(1, "Pico read while the machine runs");
        assert reads = n + 1 report "Pico: not from the card" severity failure;
        -- a bad CRC once: read again, unnoticed
        n := inits; bad_read <= bad_read + 1; wait for 1 us;
        rd(17, 2, 512, s, crc_a); expect("after a bad CRC", s, x"FE"); check(2, "read tried twice");
        assert inits = n + 1 report "no new start" severity failure;
        -- a write refused twice: the next command is refused, then all is well
        bad_write <= bad_write + 1; wait for 1 us;
        wr(4, 5, s); expect("write", s, x"05");
        rd(17, 1, 512, s, crc_a); assert s = x"40" or s = x"04" report "read after a lost write: " & to_hstring(s) severity failure;
        for i in 0 to 20000 loop cmdx(55, x"00000000", s); cmdx(17, x"00000001", s); exit when s = x"00"; end loop;
        loop x(x"FF", s); exit when s /= x"FF"; end loop; expect("read", s, x"FE");
        -- reset in the middle of that sector: the Pico gets the card; then the machine again
        for i in 0 to 99 loop x(x"FF", s); end loop;
        own_req <= '1'; c_cs <= '1'; wait for 3 us;
        pwait(x"8"); pxfer(x"03", 7, 0); check(7, "Pico after a reset");
        own_req <= '0'; wait for 3 us;
        acorn_init(ok); assert ok report "Acorn: no card after the reset" severity failure;
        rd(17, 7, 512, s, crc_a); expect("CMD17", s, x"FE"); check(7, "Acorn after the reset");
        -- another card: a write that was meant for the old one must not reach it
        id <= 2; present <= '0'; wait for 20 us;
        cmdx(24, x"00000005", s); expect("CMD24", s, x"00");
        x(x"FF", s); x(x"FE", s); for i in 0 to 513 loop x(x"11", s); end loop; x(x"FF", s); expect("taken", s, x"05");
        wait for 300 us; present <= '1'; n := writes;
        loop x(x"FF", s); exit when s = x"FF"; end loop;
        assert writes = n report "old data written to the new card" severity failure;
        report "card change OK";
        -- no card
        present <= '0'; own_req <= '1'; c_cs <= '1'; wait for 20 us;
        pxfer(x"03", 7, 0); pwait(x"F");
        own_req <= '0'; wait for 3 us;
        acorn_init(ok); assert not ok report "Acorn: a card that isn't there" severity failure;
        report "no card OK";
        present <= '1';
        for i in 0 to 50 loop acorn_init(ok); exit when ok; wait for 200 us; end loop;
        assert ok report "Acorn: card not found again" severity failure;
        rd(17, 0, 512, s, crc_a); expect("CMD17", s, x"FE"); check(0, "card put in again");
        -- an old card with byte addresses
        present <= '0'; v1 <= true; own_req <= '1'; c_cs <= '1'; wait for 20 us;
        pxfer(x"03", 7, 0); present <= '1';
        for i in 0 to 50 loop own_req <= '0'; wait for 5 us; own_req <= '1'; wait for 2 ms; status(s); exit when s(7 downto 4) = x"8"; end loop;
        assert s(7 downto 2) = "100001" report "old card: status " & to_hstring(s) severity failure;
        own_req <= '0'; wait for 3 us; acorn_init(ok); assert ok report "old card" severity failure;
        rd(17, 5, 512, s, crc_a); expect("CMD17", s, x"FE"); check(5, "old card");
        assert not in_spi report "the card is in SPI mode" severity failure;
        report "PASS";
        over <= true;
        wait;
    end process;
end architecture;
