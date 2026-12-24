-- acorn_share_tb.vhd: the Pico and a running Acorn use the card at the same time (acorn_sdc.vhd). Each writes sectors of its own,
-- reads them back and reads common ones; with bad CRCs, refused writes, and resets of the machine in between.
-- Run: bash fpga/acorn/sim/run.sh. Ends with PASS.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity acorn_share_tb is
    generic (
        CLK_HZ  : integer := 27_000_000;     -- the bridge's clock
        CORE_HZ : integer := 32_000_000;     -- the core's
        HALF    : integer := 2;              -- core clocks per half SPI clock
        LATE    : integer := 2;              -- the core takes MISO so many clocks after the rising edge (Atom: 2, others 0)
        GAP     : integer := 10;             -- core clocks between bytes
        PART    : integer := 1;              -- 1: both at work, bad CRCs; 2: refused writes, resets (run side by side)
        AVR     : boolean := true            -- AtoMMC's sequences (chip select per command), else MMFS's
    );
end entity;

architecture sim of acorn_share_tb is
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
    signal id, bad_read, bad_write, bad_w2, inits, reads, writes : integer := 1;
    signal bad_wsum : integer := 2;
    signal v1, in_spi: boolean := false;
    signal go, a_step, p_step : integer := 0;       -- phases; what each has finished
    signal a_max : time := 0 ns;                    -- the Acorn's longest wait for a sector
    signal p_ops, a_ops : integer := 0;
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
        port map (present => present, id => id, bad_read => bad_read, bad_write => bad_wsum, v1 => v1, clk => sd_clk,
                  cmd => cmd, dat0 => dat0, dat3 => dat3, inits => inits, in_spi => in_spi, reads => reads, writes => writes);
    bad_wsum <= bad_write + bad_w2;
    clash : process(cmd, dat0)
    begin
        assert cmd /= 'X' and dat0 /= 'X' report "two drivers on a card line" severity failure;
    end process;

    pico : process
        variable s   : std_logic_vector(7 downto 0);
        variable buf : sec_t;
        type seeds_t is array (4 to 7) of integer;
        variable seed : seeds_t := (others => -1);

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

        procedure check(lba : integer; what : string) is
        begin
            for i in 0 to 511 loop
                assert buf(i) = pat(lba, i) report what & ": byte " & integer'image(i) & " = " & to_hstring(buf(i)) & " not " &
                    to_hstring(pat(lba, i)) severity failure;
            end loop;
        end procedure;
        procedure wcheck(seed : integer; what : string) is
        begin
            for i in 0 to 511 loop
                assert buf(i) = wpat(seed, i) report what & ": byte " & integer'image(i) & " = " & to_hstring(buf(i)) severity failure;
            end loop;
        end procedure;

        -- write one of ours, read it back; read a common one
        procedure turn(i : integer) is variable l : integer := 4 + i mod 4;
        begin
            seed(l) := 100 + i;
            pxfer(x"05", l, seed(l)); status(s); assert s(0) = '0' report "Pico: write error" severity failure;
            pxfer(x"03", 2 + i mod 2, 0); check(2 + i mod 2, "Pico, common sector");
            pxfer(x"03", l, 0); wcheck(seed(l), "Pico, own sector");
            p_ops <= p_ops + 3;
        end procedure;
    begin
        ss <= '1'; sck <= '0'; wait for 1 us;
        pwait(x"8"); p_step <= 1;
        -- 1: both at work, the Acorn starts its card meanwhile
        if go < 1 then wait until go >= 1; end if;
        for i in 0 to 3 + 10 * (2 - PART) loop turn(i); end loop;
        p_step <= 2;
        -- 2: bad CRCs now and then
        if go < 2 then wait until go >= 2; end if;
        for i in 0 to 5 * (2 - PART) loop bad_read <= bad_read + 1; turn(i); end loop;
        p_step <= 3;
        if PART = 1 then wait; end if;
        -- 3: a write of ours is refused: we hear of it, the Acorn (reading) doesn't
        if go < 3 then wait until go >= 3; end if; wait for 100 us;
        bad_write <= bad_write + 1; wait for 1 us;
        pxfer(x"05", 4, 1); status(s); assert s(0) = '1' report "Pico: lost write not told" severity failure;
        turn(8);
        p_step <= 4;
        -- 4: a write of the Acorn's is refused: no error here
        if go < 4 then wait until go >= 4; end if;
        while a_step < 5 loop
            pxfer(x"03", 7, 0); wcheck(seed(7), "Pico, while the Acorn's write fails");
            status(s); assert s(0) = '0' report "Pico: the Acorn's error" severity failure;
        end loop;
        -- 5: the machine is reset and let go again at any moment
        if go < 5 then wait until go >= 5; end if;
        while a_step < 6 loop turn(9 + p_ops mod 16); end loop;
        -- 6: what the Acorn wrote last
        if go < 6 then wait until go >= 6; end if;
        pxfer(x"03", 0, 0); wcheck(50, "Pico reads what the Acorn wrote");
        pxfer(x"05", 5, 60); p_step <= 7;
        wait;
    end process;

    main : process
        variable s   : std_logic_vector(7 downto 0);
        variable buf : sec_t;
        variable ok  : boolean;
        variable crc_a : std_logic_vector(15 downto 0);
        variable alone : time;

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
            variable d : std_logic_vector(7 downto 0); variable k : integer := 0; variable cr : std_logic_vector(15 downto 0); variable t0 : time;
        begin
            cmdx(c, std_logic_vector(to_unsigned(lba, 32)), d); r := d;
            if d /= x"00" then return; end if;
            t0 := now;
            loop x(x"FF", d); exit when d /= x"FF"; k := k + 1; assert k < 30000 report "no token" severity failure; end loop;
            if now - t0 > a_max then a_max <= now - t0; end if;
            a_ops <= a_ops + 1;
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
        end procedure;
        procedure wcheck(seed : integer; what : string) is
        begin
            for i in 0 to 511 loop
                assert buf(i) = wpat(seed, i) report what & ": byte " & integer'image(i) & " = " & to_hstring(buf(i)) severity failure;
            end loop;
        end procedure;

        procedure get(l : integer) is
        begin rd(17, l, 512, s, crc_a); expect("CMD17", s, x"FE"); end procedure;
        procedure turn(i : integer) is variable l : integer := i mod 2;
        begin
            wr(l, 10 + i, s); assert s(4 downto 0) = "00101" report "CMD24: " & to_hstring(s) severity failure;
            get(3 - l); check(3 - l, "Acorn, common sector");
            get(l); wcheck(10 + i, "Acorn, own sector");
        end procedure;
    begin
        c_sclk <= '0'; c_cs <= '1';
        if p_step < 1 then wait until p_step >= 1; end if;
        own_req <= '0'; wait for 5 us;
        acorn_init(ok); assert ok report "Acorn: no card" severity failure;
        for i in 0 to 2 loop turn(i); end loop;
        alone := a_max;
        go <= 1; wait for 20 us;
        acorn_init(ok); assert ok report "Acorn: no card while the Pico works" severity failure;
        for i in 0 to 1 + 4 * (2 - PART) loop turn(i); end loop;
        while p_step < 2 loop turn(p_ops mod 32); end loop;
        report "at the same time OK";
        go <= 2; wait for 1 us;
        while p_step < 3 loop turn(p_ops mod 32); end loop;
        report "bad CRCs OK";
        if PART = 1 then
            report "Acorn's longest wait for a sector: alone " & time'image(alone) & ", shared " & time'image(a_max) &
                   "; transfers: Pico " & integer'image(p_ops) & ", Acorn reads " & integer'image(a_ops);
            report "PASS";
            over <= true;
            wait;
        end if;
        go <= 3; wait for 1 us;
        while p_step < 4 loop get(2); check(2, "Acorn, while the Pico's write fails"); end loop;
        report "the Pico's refused write OK";
        go <= 4; wait for 30 us;
        bad_w2 <= bad_w2 + 1; wait for 1 us;
        wr(0, 5, s); expect("write", s, x"05");
        rd(17, 2, 512, s, crc_a); assert s = x"40" or s = x"04" report "Acorn: lost write not told: " & to_hstring(s) severity failure;
        acorn_init(ok); assert ok report "Acorn: no card after a lost write" severity failure;
        get(2); check(2, "Acorn after a lost write");
        a_step <= 5; report "the Acorn's refused write OK";
        go <= 5; wait for 1 us;
        for i in 0 to 9 loop
            cmdx(17, x"00000002", s);
            wait for i * 37 us;
            own_req <= '1'; c_cs <= '1'; wait for 11 us + i * 53 us; own_req <= '0'; wait for 3 us;
            acorn_init(ok); assert ok report "Acorn: no card after a reset" severity failure;
            get(3); check(3, "Acorn after a reset");
        end loop;
        a_step <= 6; report "resets OK";
        wait for 3 ms;
        wr(0, 50, s); expect("write", s, x"05");
        go <= 6;
        if p_step < 7 then wait until p_step >= 7; end if;
        get(5); wcheck(60, "Acorn reads what the Pico wrote");
        assert not in_spi report "the card is in SPI mode" severity failure;
        report "resets: Pico transfers " & integer'image(p_ops);
        report "PASS";
        over <= true;
        wait;
    end process;
end architecture;
