-- acorn_sdc.vhd: the SD card for the Pico and for the Acorn core, with the card always in SD mode (sd_host.vhd).
-- Takes the place of acorn-tango's fpga/common/acorn_sdc.vhd, which drove the card in SPI mode.
--
-- The Pico's side is as before (FPGA-Companion SPI target 3, "SDC"; the same protocol as NanoMig's):
--   CMD 1 STATUS     reply: status, 0 (no requests from the core), 5A = the card is shared with the running machine
--                    (cores before 2026-12-24: 0), then 0
--                    status: 7..4 card state (0001 starting, 1000 ready, 1111 failed or no card),
--                            3..2 type (01 SDv1, 10 SDv2, 11 SDHC), 1 busy, 0 last write failed
--   CMD 3 MCU_READ   4 bytes sector (MSB first); then every byte answers non-zero while busy, 0 when the sector is
--                    there, then the 512 bytes follow
--   CMD 5 MCU_WRITE  4 bytes sector, 512 bytes data; then every byte answers non-zero while busy, 0 when done
-- The Pico and the core take turns, one sector at a time, also while the machine runs. Who may write where is the Pico's
-- business (acorn_disks.c): MMFS writes only inside BEEB.MMB, but the Atom's AtoMMC keeps a file system of its own.
-- (Until 2026-12-24 the Pico got the card only while the machine was held in reset: busy was always 1 while it ran.)
-- Replies are one byte behind, as in all targets of acorn_spi_slave: data_out after a strobe goes out with the next byte.
--
-- The core's side pretends to be an SDHC card in SPI mode, with what MMFS and AtoMMC use: CMD0, 1, 8, 10, 12, 13, 16, 17,
-- 24, 55+41, 58, 59. Everything else is an illegal command. An SDSC card looks like an SDHC one (sd_host converts).
-- An SPI card can't tell the core later that a write failed, so the next read or write is refused once instead.

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity acorn_sdc is
    generic (
        CLK_HZ : integer := 27_000_000;
        SIM    : boolean := false
    );
    port (
        clk            : in  std_logic;

        -- from acorn_spi_slave (target 3)
        data_in_strobe : in  std_logic;
        data_in_start  : in  std_logic;
        data_in        : in  std_logic_vector(7 downto 0);
        data_out       : out std_logic_vector(7 downto 0);

        own_req        : in  std_logic;   -- the machine is held in reset

        -- the core's SPI port, in its own clock
        core_clk       : in  std_logic;
        core_cs        : in  std_logic;
        core_sclk      : in  std_logic;
        core_mosi      : in  std_logic;
        core_miso      : out std_logic;

        -- the card
        sd_clk         : out std_logic;
        cmd_o, cmd_oe  : out std_logic;
        cmd_i          : in  std_logic;
        dat_o, dat_oe  : out std_logic;
        dat_i          : in  std_logic
    );
end entity;

architecture rtl of acorn_sdc is
    type ram_t is array (0 to 511) of std_logic_vector(7 downto 0);
    -- one sector each for the Pico and the core
    signal p_ram, c_ram : ram_t;
    signal pr_addr, cr_addr : unsigned(8 downto 0);
    signal pr_din, cr_din   : std_logic_vector(7 downto 0);
    signal pr_we, cr_we     : std_logic;
    signal p_q, c_q         : std_logic_vector(7 downto 0);

    -- card driver
    signal h_restart, h_rd, h_wr, h_done, h_err, h_ready, h_failed : std_logic := '0';
    signal h_lba     : std_logic_vector(31 downto 0) := (others => '0');
    signal h_type    : std_logic_vector(1 downto 0);
    signal h_cid     : std_logic_vector(127 downto 0);
    signal hb_addr   : unsigned(8 downto 0);
    signal hb_we     : std_logic;
    signal hb_din, hb_q : std_logic_vector(7 downto 0);
    signal h_active, h_core : std_logic := '0';          -- a transfer runs; it is the core's
    signal own_req_d : std_logic := '0';

    -- Pico side
    type pstate_t is (P_IDLE, P_STATUS, P_LBA, P_RD_WAIT, P_RD_DATA, P_WR_DATA, P_WR_WAIT);
    signal ps        : pstate_t := P_IDLE;
    signal p_cmd     : std_logic_vector(7 downto 0) := x"00";
    signal lba       : std_logic_vector(31 downto 0) := (others => '0');
    signal lba_n     : integer range 0 to 3 := 0;
    signal p_addr    : unsigned(8 downto 0) := (others => '0');
    signal p_we      : std_logic := '0';
    signal p_din     : std_logic_vector(7 downto 0) := x"00";
    signal p_rd, p_wr: std_logic := '0';     -- a request, until it is done
    signal p_done    : std_logic := '0';
    signal p_fin     : std_logic := '0';     -- pulse: the Pico's request is done
    signal wr_err    : std_logic := '0';
    signal dout      : std_logic_vector(7 downto 0) := x"00";
    signal card_state: std_logic_vector(3 downto 0);
    signal busy      : std_logic;

    -- core side: bytes
    signal rx        : std_logic_vector(7 downto 0);
    signal rx_tog    : std_logic;
    signal tog_s     : std_logic_vector(2 downto 0) := "000";
    signal cs_s      : std_logic_vector(1 downto 0) := "11";
    signal ev        : std_logic;            -- a byte has come
    signal ev_d      : std_logic_vector(1 downto 0) := "00";
    signal tx, tx_n  : std_logic_vector(7 downto 0) := x"FF";
    -- core side: the pretended card
    type estate_t is (E_CMD, E_RD_TOKEN, E_RD_DATA, E_RD_CRC, E_WR_TOKEN, E_WR_DATA, E_WR_BUSY);
    signal es        : estate_t := E_CMD;
    signal cn        : integer range 0 to 5 := 0;       -- bytes of a command so far
    signal cmd       : std_logic_vector(39 downto 0) := (others => '0');
    signal rq        : std_logic_vector(39 downto 0) := (others => '1');     -- the reply
    signal rqn       : integer range 0 to 5 := 0;
    signal en        : integer range 0 to 515 := 0;
    signal app, idle : std_logic := '0';
    signal is_cid    : std_logic := '0';
    signal cid_sh    : std_logic_vector(127 downto 0) := (others => '0');
    signal crc       : std_logic_vector(15 downto 0) := (others => '0');
    signal c_want, c_wr, c_have, c_err, c_wrfail : std_logic := '0';
    signal c_lba     : std_logic_vector(31 downto 0) := (others => '0');
    signal c_addr    : unsigned(8 downto 0) := (others => '0');
    signal c_we      : std_logic := '0';
    signal c_din     : std_logic_vector(7 downto 0) := x"00";
    signal c_restart : std_logic := '0';
    signal c_go      : std_logic;
    signal was_failed: std_logic := '0';

    function crc_byte(c : std_logic_vector(15 downto 0); d : std_logic_vector(7 downto 0)) return std_logic_vector is
        variable r : std_logic_vector(15 downto 0);
        variable f : std_logic;
    begin
        r := c;
        for i in 7 downto 0 loop
            f := r(15) xor d(i);
            r := r(14 downto 12) & (r(11) xor f) & r(10 downto 5) & (r(4) xor f) & r(3 downto 0) & f;
        end loop;
        return r;
    end function;
begin
    host : entity work.sd_host
        generic map (CLK_HZ => CLK_HZ, SIM => SIM)
        port map (clk => clk, restart => h_restart, req_rd => h_rd, req_wr => h_wr, lba => h_lba, done => h_done,
                  err => h_err, ready => h_ready, failed => h_failed, card_type => h_type, cid => h_cid,
                  buf_addr => hb_addr, buf_we => hb_we, buf_din => hb_din, buf_q => hb_q,
                  sd_clk => sd_clk, cmd_o => cmd_o, cmd_oe => cmd_oe, cmd_i => cmd_i,
                  dat_o => dat_o, dat_oe => dat_oe, dat_i => dat_i);

    -- the two sector buffers: the card driver has a buffer while it works for its side
    pr_addr <= hb_addr when h_active = '1' and h_core = '0' else p_addr;
    pr_din  <= hb_din  when h_active = '1' and h_core = '0' else p_din;
    pr_we   <= hb_we   when h_active = '1' and h_core = '0' else p_we;
    cr_addr <= hb_addr when h_active = '1' and h_core = '1' else c_addr;
    cr_din  <= hb_din  when h_active = '1' and h_core = '1' else c_din;
    cr_we   <= hb_we   when h_active = '1' and h_core = '1' else c_we;
    hb_q    <= c_q when h_core = '1' else p_q;
    process(clk)
    begin
        if rising_edge(clk) then
            if pr_we = '1' then p_ram(to_integer(pr_addr)) <= pr_din; end if;
            p_q <= p_ram(to_integer(pr_addr));
        end if;
    end process;
    process(clk)
    begin
        if rising_edge(clk) then
            if cr_we = '1' then c_ram(to_integer(cr_addr)) <= cr_din; end if;
            c_q <= c_ram(to_integer(cr_addr));
        end if;
    end process;

    -- who gets the card driver
    c_go <= '1' when h_active = '0' and c_want = '1' and c_we = '0' and p_rd = '0' and p_wr = '0' else '0';
    process(clk)
    begin
        if rising_edge(clk) then
            p_fin     <= '0';
            own_req_d <= own_req;
            h_restart <= (own_req and not own_req_d) or c_restart;
            if h_active = '0' then
                if (p_rd = '1' or p_wr = '1') and p_fin = '0' and p_we = '0' then
                    h_active <= '1'; h_core <= '0'; h_lba <= lba; h_rd <= p_rd; h_wr <= p_wr;
                elsif c_go = '1' then
                    h_active <= '1'; h_core <= '1'; h_lba <= c_lba; h_rd <= not c_wr; h_wr <= c_wr;
                end if;
            elsif h_done = '1' then
                h_active <= '0'; h_rd <= '0'; h_wr <= '0';
                if h_core = '0' then
                    p_fin <= '1';
                    if h_wr = '1' then wr_err <= h_err; end if;
                end if;
            end if;
        end if;
    end process;

    ---------------------------------------------------------------------------------------------------------------
    -- Pico side
    ---------------------------------------------------------------------------------------------------------------
    card_state <= "1111" when h_failed = '1' else "1000" when h_ready = '1' else "0001";
    -- the core's own transfers don't count while it runs: a request waits its turn. In the reset they do: the last one ends first
    busy <= '1' when (h_active = '1' and own_req = '1') or p_rd = '1' or p_wr = '1' or (h_ready = '0' and h_failed = '0') else '0';
    process(clk)
    begin
        if rising_edge(clk) then
            p_we <= '0';
            if p_fin = '1' then
                p_done <= '1'; p_rd <= '0'; p_wr <= '0';
            end if;

            if data_in_strobe = '1' then
                if data_in_start = '1' then
                    p_cmd <= data_in;
                    lba_n <= 0;
                    dout  <= x"00";
                    ps    <= P_IDLE;
                    if data_in = x"01" then
                        dout <= card_state & h_type & busy & wr_err;
                        ps   <= P_STATUS;
                    elsif (data_in = x"03" or data_in = x"05") and p_rd = '0' and p_wr = '0' then
                        ps <= P_LBA;
                    end if;
                else
                    case ps is
                        when P_STATUS =>
                            if lba_n = 1 then dout <= x"5A"; else dout <= x"00"; end if;
                            if lba_n < 3 then lba_n <= lba_n + 1; end if;
                        when P_LBA =>
                            lba <= lba(23 downto 0) & data_in;
                            if lba_n = 3 then
                                p_addr <= (others => '0');
                                if p_cmd = x"03" then
                                    p_rd   <= '1';
                                    p_done <= '0';
                                    dout   <= x"01";
                                    ps     <= P_RD_WAIT;
                                else
                                    ps     <= P_WR_DATA;
                                end if;
                            else
                                lba_n <= lba_n + 1;
                            end if;
                        when P_RD_WAIT =>
                            if p_done = '1' then
                                dout <= x"00"; ps <= P_RD_DATA;
                            else
                                dout <= x"01";
                            end if;
                        when P_RD_DATA =>                -- p_q holds the byte at p_addr
                            dout   <= p_q;
                            p_addr <= p_addr + 1;
                            if p_addr = 511 then ps <= P_IDLE; end if;
                        when P_WR_DATA =>
                            p_din <= data_in;
                            p_we  <= '1';
                            dout  <= x"01";
                            if p_addr = 511 then
                                p_wr   <= '1';
                                p_done <= '0';
                                ps     <= P_WR_WAIT;
                            end if;
                        when P_WR_WAIT =>
                            if p_done = '1' then
                                dout <= x"00"; ps <= P_IDLE;
                            else
                                dout <= x"01";
                            end if;
                        when others =>
                            dout <= x"00";
                    end case;
                end if;
            end if;

            -- after a write strobe: the next buffer place (p_we is one clock: the address moves after it)
            if p_we = '1' then p_addr <= p_addr + 1; end if;
        end if;
    end process;
    data_out <= dout;

    ---------------------------------------------------------------------------------------------------------------
    -- core side
    ---------------------------------------------------------------------------------------------------------------
    port_i : entity work.spi_card_port
        port map (clk => core_clk, cs => core_cs, sclk => core_sclk, mosi => core_mosi, miso => core_miso,
                  rx => rx, rx_tog => rx_tog, tx => tx);

    ev <= tog_s(2) xor tog_s(1);
    process(clk)
        variable r1 : std_logic_vector(7 downto 0);
        variable d  : std_logic_vector(7 downto 0);
        variable up : std_logic;             -- the card can be used

        -- the reply: a byte of FF (the reply to the command's last byte), R1, then up to four more
        procedure reply(b : std_logic_vector(7 downto 0)) is
        begin
            rq <= b & x"FFFFFFFF"; rqn <= 1;
        end procedure;
        procedure reply4(b : std_logic_vector(7 downto 0); w : std_logic_vector(31 downto 0)) is
        begin
            rq <= b & w; rqn <= 5;
        end procedure;
    begin
        if rising_edge(clk) then
            tog_s     <= tog_s(1 downto 0) & rx_tog;
            cs_s      <= cs_s(0) & core_cs;
            c_we      <= '0';
            c_restart <= '0';
            up        := h_ready;
            if h_failed = '1' then was_failed <= '1'; elsif h_ready = '1' then was_failed <= '0'; end if;

            -- the card driver works for us / is done; a result is ours only if nothing newer was asked meanwhile
            if h_active = '1' and h_core = '1' and h_done = '1' then
                if c_want = '0' then c_have <= '1'; c_err <= h_err; end if;
                if h_wr = '1' and h_err = '1' then c_wrfail <= '1'; end if;
            end if;
            if c_go = '1' then c_want <= '0'; end if;

            if c_we = '1' then c_addr <= c_addr + 1; end if;

            if ev = '1' then
                tx_n <= x"FF";

                if es = E_WR_DATA then
                    if en < 512 then c_din <= rx; c_we <= '1'; end if;
                    if en = 513 then
                        tx_n   <= x"05";               -- data taken; now busy
                        c_wr   <= '1';
                        c_want <= '1';
                        c_have <= '0';
                        es     <= E_WR_BUSY;
                    else
                        en <= en + 1;
                    end if;

                elsif es = E_WR_BUSY then
                    if c_have = '1' then es <= E_CMD; else tx_n <= x"00"; end if;

                elsif cn = 0 and rx(7 downto 6) = "01" then      -- a command, also in the middle of a read
                    cmd <= x"00000000" & rx;
                    cn  <= 1;
                    es  <= E_CMD;
                    rqn <= 0;

                elsif cn > 0 and cn < 5 then
                    cmd <= cmd(31 downto 0) & rx;
                    cn  <= cn + 1;

                elsif cn = 5 then                                -- its CRC byte: the command is complete
                    cn  <= 0;
                    app <= '0';
                    r1  := "0000000" & idle;
                    case to_integer(unsigned(cmd(37 downto 32))) is
                        when 0 =>
                            c_wrfail <= '0';                     -- a new start: an old failure means nothing now
                            if up = '1' or (h_failed = '0' and was_failed = '0') then
                                idle <= '1'; reply(x"01");
                            else
                                c_restart <= '1';                -- no card: no answer, but look for one again
                            end if;
                        when 1 | 41 =>
                            if app = '0' and cmd(37 downto 32) = "101001" then reply(r1 or x"04");
                            elsif up = '1' or h_failed = '1' or was_failed = '1' then   -- (no card: CMD58 tells)
                                idle <= '0'; reply(x"00");
                            else reply(x"01"); end if;
                        when 8  => reply4(r1, x"00000" & cmd(11 downto 0));
                        when 55 => app <= '1'; reply(r1);
                        when 58 =>
                            if up = '1' then reply4(r1, x"C0FF8000");
                            elsif h_failed = '0' and was_failed = '0' then reply4(r1, x"00FF8000"); end if;
                        when 12 | 16 | 59 => reply(r1);
                        when 13 => reply4(r1, x"00FFFFFF");
                        when 10 =>
                            if up = '0' or idle = '1' then reply(r1 or x"04");
                            else reply(r1); is_cid <= '1'; cid_sh <= h_cid; c_have <= '1'; c_err <= '0'; es <= E_RD_TOKEN; end if;
                        when 17 | 24 =>
                            if up = '0' or idle = '1' then c_wrfail <= '0'; reply(r1 or x"04");   -- (being started again)
                            elsif c_wrfail = '1' then c_wrfail <= '0'; reply(x"40");
                            else
                                reply(x"00");
                                c_lba  <= cmd(31 downto 0);
                                c_have <= '0';
                                is_cid <= '0';
                                c_addr <= (others => '0');
                                if cmd(37 downto 32) = "010001" then
                                    c_wr <= '0'; c_want <= '1'; es <= E_RD_TOKEN;
                                else
                                    es <= E_WR_TOKEN;
                                end if;
                            end if;
                        when others => reply(r1 or x"04");
                    end case;

                elsif rqn > 0 then
                    tx_n <= rq(39 downto 32);
                    rq   <= rq(31 downto 0) & x"FF";
                    rqn  <= rqn - 1;

                else
                    case es is
                        when E_RD_TOKEN =>
                            en  <= 0;
                            crc <= (others => '0');
                            if c_have = '1' then
                                if c_err = '1' then tx_n <= x"08"; es <= E_CMD;       -- error token
                                else tx_n <= x"FE"; es <= E_RD_DATA; end if;
                            end if;
                        when E_RD_DATA =>                        -- c_q holds the byte at c_addr
                            if is_cid = '1' then d := cid_sh(127 downto 120); else d := c_q; end if;
                            tx_n   <= d;
                            crc    <= crc_byte(crc, d);
                            cid_sh <= cid_sh(119 downto 0) & x"FF";
                            c_addr <= c_addr + 1;
                            en     <= en + 1;
                            if en = 511 or (is_cid = '1' and en = 15) then en <= 0; es <= E_RD_CRC; end if;
                        when E_RD_CRC =>
                            tx_n <= crc(15 downto 8);
                            crc  <= crc(7 downto 0) & x"FF";
                            if en = 1 then es <= E_CMD; else en <= 1; end if;
                        when E_WR_TOKEN =>
                            if rx = x"FE" then en <= 0; es <= E_WR_DATA; end if;
                        when others => null;
                    end case;
                end if;
            end if;

            -- the new byte goes to the port three clocks later: by then the old one's last bit has been taken
            ev_d <= ev_d(0) & ev;
            if ev_d(1) = '1' then tx <= tx_n; end if;

            if cs_s(1) = '1' or own_req = '1' then
                cn  <= 0;
                rqn <= 0;
                app <= app and not own_req;
                if es /= E_WR_BUSY then es <= E_CMD; tx <= x"FF";
                elsif c_have = '1' then es <= E_CMD; tx <= x"FF";
                else tx <= x"00"; end if;
            end if;
        end if;
    end process;
end architecture;
