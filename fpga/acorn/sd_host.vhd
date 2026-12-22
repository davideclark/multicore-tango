-- sd_host.vhd: SD card driver in SD mode, one data line (CMD, CLK, DAT0; DAT3 only has to stay high).
--
-- NanoMig needs the card in SD mode, and a card that was once put in SPI mode stays there until its power goes. So the
-- Acorn cores' bridge talks SD mode too (acorn_sdc.vhd), and switching machines needs no power cycle.
-- One data line, because the Atom's and Electron's mouse port has DAT1 and DAT2. CMD0 ends NanoMig's 4-bit mode.
--
-- A request that fails is tried once more after a new start of the card, unless a different card answers then.
-- Buffer: synchronous RAM outside, buf_q valid one clock after buf_addr.

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity sd_host is
    generic (
        CLK_HZ   : integer := 27_000_000;
        SIM      : boolean := false          -- short waits
    );
    port (
        clk      : in  std_logic;
        restart  : in  std_logic;                      -- pulse: start the card again if it has failed
        req_rd   : in  std_logic;                      -- level, until done
        req_wr   : in  std_logic;
        lba      : in  std_logic_vector(31 downto 0);
        done     : out std_logic;                      -- pulse, with err
        err      : out std_logic;
        ready    : out std_logic;
        failed   : out std_logic;
        card_type: out std_logic_vector(1 downto 0);   -- 01 SDv1, 10 SDv2, 11 SDHC
        cid      : out std_logic_vector(127 downto 0);

        buf_addr : out unsigned(8 downto 0);
        buf_we   : out std_logic;
        buf_din  : out std_logic_vector(7 downto 0);
        buf_q    : in  std_logic_vector(7 downto 0);

        sd_clk   : out std_logic;
        cmd_o    : out std_logic;
        cmd_oe   : out std_logic;
        cmd_i    : in  std_logic;
        dat_o    : out std_logic;
        dat_oe   : out std_logic;
        dat_i    : in  std_logic
    );
end entity;

architecture rtl of sd_host is
    constant SLOW_HALF : integer := CLK_HZ / 800_000 + 1;                 -- under 400 kHz while the card starts
    constant FAST_HALF : integer := (CLK_HZ + 27_999_999) / 28_000_000;   -- 13.5 MHz from 27, 12 MHz from 48

    function pick(c : boolean; a, b : integer) return integer is
    begin
        if c then return a; else return b; end if;
    end function;
    constant POWER_CLKS : integer := pick(SIM, 100, 4096);                -- 10 ms, at least 74 clocks
    constant RD_TMO     : integer := pick(SIM, 20_000, 4_000_000);        -- about 0.3 s
    constant WR_TMO     : integer := pick(SIM, 40_000, 13_500_000);       -- about 1 s
    constant ACMD_TRIES : integer := pick(SIM, 20, 6000);                 -- about 2 s

    signal div       : integer range 0 to SLOW_HALF := 0;
    signal fast      : std_logic := '0';
    signal clk_r     : std_logic := '0';
    signal rise, fall: std_logic;     -- this clock edge makes the card's clock rise (sample) or fall (change)

    -- command engine
    type cstate_t is (K_IDLE, K_SEND, K_WAIT, K_RECV, K_GAP);
    signal ks        : cstate_t := K_IDLE;
    signal k_start   : std_logic := '0';
    signal k_done    : std_logic := '0';
    signal k_ok      : std_logic := '0';
    signal k_idx     : std_logic_vector(5 downto 0) := (others => '0');
    signal k_arg     : std_logic_vector(31 downto 0) := (others => '0');
    type resp_t is (R_NONE, R_CRC, R_OCR, R_LONG);
    signal k_resp    : resp_t := R_NONE;
    signal sh        : std_logic_vector(39 downto 0) := (others => '1');
    signal long_sh   : std_logic_vector(127 downto 0) := (others => '0');
    signal crc7      : std_logic_vector(6 downto 0) := (others => '0');
    signal kn        : integer range 0 to 255 := 0;
    signal cmd_r     : std_logic := '1';
    signal cmd_oe_r  : std_logic := '1';
    signal r_arg     : std_logic_vector(31 downto 0) := (others => '0');
    signal sent      : std_logic := '0';     -- pulse: the command's last bit is out

    -- data engine
    type dstate_t is (D_IDLE, D_RD_WAIT, D_RD, D_RD_CRC, D_WR_GAP, D_WR, D_WR_CRC, D_WR_STOP, D_WR_STAT, D_WR_STAT3, D_BUSY);
    signal ds        : dstate_t := D_IDLE;
    signal go_rd, go_wr, d_abort, go_busy : std_logic := '0';
    signal d_done    : std_logic := '0';
    signal d_ok      : std_logic := '0';
    signal d_bad     : std_logic := '0';
    signal dn        : integer range 0 to 4095 := 0;
    signal dtmo      : integer range 0 to WR_TMO := 0;
    signal crc16     : std_logic_vector(15 downto 0) := (others => '0');
    signal d_sh      : std_logic_vector(7 downto 0) := x"FF";
    signal addr      : unsigned(8 downto 0) := (others => '0');
    signal dat_r     : std_logic := '1';
    signal dat_oe_r  : std_logic := '0';

    -- sequence
    type state_t is (S_POWER, S_CMD0, S_CMD8, S_CMD8_R, S_CMD55, S_ACMD41, S_ACMD41_R, S_CMD2, S_CMD3, S_CMD7, S_CMD7_R,
                     S_CMD7_BUSY, S_CMD16, S_CMD16_R, S_RETRY_INIT, S_READY, S_FAILED,
                     S_XFER, S_RD_R, S_WR_R, S_DATA, S_XFER_BAD, S_CMD);
    signal st, ret   : state_t := S_POWER;
    signal pcnt      : integer range 0 to 4096 := 0;
    signal tries     : integer range 0 to 6000 := 0;
    signal cmd8_n    : integer range 0 to 3 := 0;
    signal init_n    : integer range 0 to 3 := 0;
    signal v2, hc    : std_logic := '0';
    signal cid_r     : std_logic_vector(127 downto 0) := (others => '0');
    signal again     : std_logic := '0';      -- the request is being tried the second time
    signal same_card : std_logic := '1';
    signal wr_now    : std_logic := '0';
    signal d_seen, d_seen_ok : std_logic := '0';
    -- R1 bits that spoil a transfer: out of range, address, write protected, locked, CRC, illegal command, error (as NanoMig)
    constant R1_ERR  : std_logic_vector(31 downto 0) := x"C6C80000";

    function next7(c : std_logic_vector(6 downto 0); b : std_logic) return std_logic_vector is
        variable f : std_logic;
    begin
        f := c(6) xor b;
        return c(5 downto 3) & (c(2) xor f) & c(1 downto 0) & f;
    end function;
    function next16(c : std_logic_vector(15 downto 0); b : std_logic) return std_logic_vector is
        variable f : std_logic;
    begin
        f := c(15) xor b;
        return c(14 downto 12) & (c(11) xor f) & c(10 downto 5) & (c(4) xor f) & c(3 downto 0) & f;
    end function;
begin
    sd_clk <= clk_r;
    cmd_o  <= cmd_r;  cmd_oe <= cmd_oe_r;
    dat_o  <= dat_r;  dat_oe <= dat_oe_r;
    cid    <= cid_r;
    ready  <= '1' when st = S_READY or again = '1' or st = S_XFER or st = S_RD_R or st = S_WR_R or st = S_DATA else '0';
    failed <= '1' when st = S_FAILED else '0';
    card_type <= "11" when hc = '1' else "10" when v2 = '1' else "01";

    -- the card's clock runs all the time
    rise <= '1' when div = 0 and clk_r = '0' else '0';
    fall <= '1' when div = 0 and clk_r = '1' else '0';
    process(clk)
    begin
        if rising_edge(clk) then
            if div = 0 then
                clk_r <= not clk_r;
                if fast = '1' then div <= FAST_HALF - 1; else div <= SLOW_HALF - 1; end if;
            else
                div <= div - 1;
            end if;
        end if;
    end process;

    ---------------------------------------------------------------------------------------------------------------
    -- commands: 48 bits out, the reply in, 8 clocks of rest
    ---------------------------------------------------------------------------------------------------------------
    process(clk)
        variable b : std_logic;
    begin
        if rising_edge(clk) then
            k_done <= '0';
            sent   <= '0';
            case ks is
                when K_IDLE =>
                    cmd_r <= '1'; cmd_oe_r <= '1';
                    if k_start = '1' then
                        sh   <= "01" & k_idx & k_arg;
                        crc7 <= (others => '0');
                        kn   <= 0;
                        ks   <= K_SEND;
                    end if;
                when K_SEND =>
                    if fall = '1' then
                        kn <= kn + 1;
                        if kn < 40 then
                            cmd_r <= sh(39);
                            crc7  <= next7(crc7, sh(39));
                            sh    <= sh(38 downto 0) & '1';
                        elsif kn < 47 then
                            cmd_r <= crc7(6);
                            crc7  <= crc7(5 downto 0) & '1';
                        elsif kn = 47 then
                            cmd_r <= '1';
                        else
                            sent <= '1';
                            kn   <= 0;
                            crc7 <= (others => '0');
                            if k_resp = R_NONE then
                                k_ok <= '1'; ks <= K_GAP;
                            else
                                cmd_oe_r <= '0'; ks <= K_WAIT;
                            end if;
                        end if;
                    end if;
                when K_WAIT =>
                    if rise = '1' then
                        if cmd_i = '0' then
                            kn <= 1; ks <= K_RECV;
                            sh <= (others => '0');
                        elsif kn = 250 then
                            k_ok <= '0'; kn <= 0; ks <= K_GAP;
                        else
                            kn <= kn + 1;
                        end if;
                    end if;
                when K_RECV =>                    -- kn = number of the bit that comes now
                    if rise = '1' then
                        b  := cmd_i;
                        kn <= kn + 1;
                        if k_resp = R_LONG then
                            if kn >= 8 then long_sh <= long_sh(126 downto 0) & b; end if;
                            if kn = 135 then k_ok <= '1'; kn <= 0; ks <= K_GAP; end if;
                        else
                            if kn < 40 then
                                sh   <= sh(38 downto 0) & b;
                                crc7 <= next7(crc7, b);
                            elsif kn < 47 then
                                if k_resp = R_CRC and b /= crc7(6) then sh(39) <= '1'; end if;   -- marks a bad reply
                                crc7 <= crc7(5 downto 0) & '0';
                            else
                                if sh(39) = '0' and (k_resp = R_OCR or sh(37 downto 32) = k_idx) then k_ok <= '1';
                                else k_ok <= '0'; end if;
                                r_arg <= sh(31 downto 0);
                                kn <= 0; ks <= K_GAP;
                            end if;
                        end if;
                    end if;
                when K_GAP =>
                    if fall = '1' then
                        cmd_r <= '1'; cmd_oe_r <= '1';
                        if kn = 9 then k_done <= '1'; ks <= K_IDLE; else kn <= kn + 1; end if;
                    end if;
            end case;
        end if;
    end process;

    ---------------------------------------------------------------------------------------------------------------
    -- data on DAT0
    ---------------------------------------------------------------------------------------------------------------
    buf_addr <= addr;
    process(clk)
    begin
        if rising_edge(clk) then
            d_done <= '0';
            buf_we <= '0';
            case ds is
                when D_IDLE =>
                    dat_oe_r <= '0'; dat_r <= '1';
                    dn    <= 0;
                    dtmo  <= 0;
                    crc16 <= (others => '0');
                    d_bad <= '0';
                    addr  <= (others => '0');
                    if    go_rd = '1' then ds <= D_RD_WAIT;
                    elsif go_wr = '1' then ds <= D_WR_GAP;
                    elsif go_busy = '1' then ds <= D_BUSY; end if;

                when D_RD_WAIT =>
                    if rise = '1' then
                        if dat_i = '0' then ds <= D_RD;
                        elsif dtmo = RD_TMO then d_ok <= '0'; d_done <= '1'; ds <= D_IDLE;
                        else dtmo <= dtmo + 1; end if;
                    end if;
                when D_RD =>
                    if rise = '1' then
                        d_sh  <= d_sh(6 downto 0) & dat_i;
                        crc16 <= next16(crc16, dat_i);
                        if dn mod 8 = 7 then
                            buf_din <= d_sh(6 downto 0) & dat_i;
                            buf_we  <= '1';
                            addr    <= to_unsigned(dn / 8, 9);
                        end if;
                        if dn = 4095 then dn <= 0; ds <= D_RD_CRC; else dn <= dn + 1; end if;
                    end if;
                when D_RD_CRC =>
                    if rise = '1' then
                        crc16 <= crc16(14 downto 0) & '0';
                        if dn < 16 and dat_i /= crc16(15) then d_bad <= '1'; end if;
                        if dn = 16 then d_ok <= not d_bad; d_done <= '1'; ds <= D_IDLE; else dn <= dn + 1; end if;
                    end if;

                when D_WR_GAP =>                  -- a few clocks after the reply, then the start bit
                    d_sh <= buf_q;
                    if fall = '1' then
                        if dn = 4 then
                            dat_oe_r <= '1'; dat_r <= '0';
                            dn <= 0; ds <= D_WR;
                        else
                            dn <= dn + 1; dat_oe_r <= '1'; dat_r <= '1';
                        end if;
                    end if;
                when D_WR =>
                    if fall = '1' then
                        dat_r <= d_sh(7);
                        crc16 <= next16(crc16, d_sh(7));
                        d_sh  <= d_sh(6 downto 0) & '1';
                        if dn mod 8 = 0 then addr <= addr + 1; end if;   -- the next byte is fetched in time
                        if dn mod 8 = 7 then d_sh <= buf_q; end if;
                        if dn = 4095 then dn <= 0; ds <= D_WR_CRC; else dn <= dn + 1; end if;
                    end if;
                when D_WR_CRC =>
                    if fall = '1' then
                        dat_r <= crc16(15);
                        crc16 <= crc16(14 downto 0) & '0';
                        if dn = 15 then dn <= 0; ds <= D_WR_STOP; else dn <= dn + 1; end if;
                    end if;
                when D_WR_STOP =>
                    if fall = '1' then
                        dat_r <= '1';
                        if dn = 1 then dat_oe_r <= '0'; dn <= 0; ds <= D_WR_STAT; else dn <= dn + 1; end if;
                    end if;
                when D_WR_STAT =>                 -- the card's answer: 0, three bits (010 = taken), 1
                    if rise = '1' then
                        if dat_i = '0' then dn <= 0; ds <= D_WR_STAT3;
                        elsif dn = 100 then d_ok <= '0'; d_done <= '1'; ds <= D_IDLE;
                        else dn <= dn + 1; end if;
                    end if;
                when D_WR_STAT3 =>
                    if rise = '1' then
                        d_sh <= d_sh(6 downto 0) & dat_i;
                        dn   <= dn + 1;
                        if dn = 3 then
                            if d_sh(2 downto 0) /= "010" then d_bad <= '1'; end if;
                            dn <= 0; ds <= D_BUSY;
                        end if;
                    end if;
                when D_BUSY =>                    -- DAT0 low while the card writes; it may start two clocks late
                    if rise = '1' then
                        if dat_i = '0' then dn <= 0; elsif dn < 4 then dn <= dn + 1; end if;
                        if dat_i = '1' and dn = 3 then d_ok <= not d_bad; d_done <= '1'; ds <= D_IDLE;
                        elsif dtmo = WR_TMO then d_ok <= '0'; d_done <= '1'; ds <= D_IDLE;
                        else dtmo <= dtmo + 1; end if;
                    end if;
            end case;
            if d_abort = '1' then ds <= D_IDLE; d_done <= '0'; end if;
        end if;
    end process;

    ---------------------------------------------------------------------------------------------------------------
    -- start and transfers
    ---------------------------------------------------------------------------------------------------------------
    process(clk)
        procedure command(idx : integer; arg : std_logic_vector(31 downto 0); resp : resp_t; next_st : state_t) is
        begin
            k_idx   <= std_logic_vector(to_unsigned(idx, 6));
            k_arg   <= arg;
            k_resp  <= resp;
            k_start <= '1';
            ret     <= next_st;
            st      <= S_CMD;
        end procedure;
    begin
        if rising_edge(clk) then
            k_start <= '0';
            done    <= '0';
            go_rd    <= '0';
            go_wr    <= '0';
            d_abort <= '0';
            go_busy <= '0';
            if d_done = '1' then d_seen <= '1'; d_seen_ok <= d_ok; end if;

            case st is
                when S_CMD =>
                    if k_done = '1' then st <= ret; end if;

                when S_POWER =>
                    fast   <= '0';
                    cmd8_n <= 0;
                    tries  <= 0;
                    v2     <= '0';
                    hc     <= '0';
                    if fall = '1' then
                        if pcnt = POWER_CLKS then pcnt <= 0; st <= S_CMD0; else pcnt <= pcnt + 1; end if;
                    end if;
                when S_CMD0 =>
                    command(0, x"00000000", R_NONE, S_CMD8);
                when S_CMD8 =>
                    command(8, x"000001AA", R_CRC, S_CMD8_R);
                when S_CMD8_R =>                       -- no reply (three times): an SDv1 card, or none
                    if k_ok = '1' and r_arg(11 downto 0) = x"1AA" then v2 <= '1'; st <= S_CMD55;
                    elsif cmd8_n = 2 then st <= S_CMD55;
                    else cmd8_n <= cmd8_n + 1; st <= S_CMD0; end if;
                when S_CMD55 =>
                    command(55, x"00000000", R_CRC, S_ACMD41);
                when S_ACMD41 =>
                    if k_ok = '0' then st <= S_RETRY_INIT;
                    else command(41, '0' & v2 & "000000" & x"300000", R_OCR, S_ACMD41_R); end if;
                when S_ACMD41_R =>
                    if k_ok = '0' or tries = ACMD_TRIES then st <= S_RETRY_INIT;
                    elsif r_arg(31) = '1' then hc <= r_arg(30) and v2; st <= S_CMD2;
                    else tries <= tries + 1; st <= S_CMD55; end if;
                when S_CMD2 =>
                    command(2, x"00000000", R_LONG, S_CMD3);
                when S_CMD3 =>
                    if k_ok = '0' then st <= S_RETRY_INIT;
                    else
                        if long_sh /= cid_r then same_card <= '0'; end if;
                        cid_r <= long_sh;
                        command(3, x"00000000", R_CRC, S_CMD7);
                    end if;
                when S_CMD7 =>
                    if k_ok = '0' then st <= S_RETRY_INIT;
                    else
                        command(7, r_arg(31 downto 16) & x"0000", R_CRC, S_CMD7_R);
                    end if;
                when S_CMD7_R =>
                    if k_ok = '0' then st <= S_RETRY_INIT;
                    else fast <= '1'; d_seen <= '0'; go_busy <= '1'; st <= S_CMD7_BUSY; end if;
                when S_CMD7_BUSY =>
                    if d_seen = '1' then
                        if d_seen_ok = '1' then st <= S_CMD16; else st <= S_RETRY_INIT; end if;
                    end if;
                when S_CMD16 =>
                    command(16, x"00000200", R_CRC, S_CMD16_R);
                when S_CMD16_R =>
                    if k_ok = '0' then st <= S_RETRY_INIT;
                    else init_n <= 0; st <= S_READY; end if;

                when S_RETRY_INIT =>
                    if init_n = 2 then
                        init_n <= 0;
                        st     <= S_FAILED;
                    else
                        init_n <= init_n + 1;
                        st     <= S_POWER;
                    end if;
                when S_FAILED =>
                    if again = '1' then
                        again <= '0'; done <= '1'; err <= '1';
                    elsif (req_rd = '1' or req_wr = '1') and done = '0' then
                        done <= '1'; err <= '1';      -- no card
                    elsif restart = '1' then
                        st <= S_POWER;
                    end if;

                when S_READY =>
                    if again = '1' and same_card = '0' then
                        again <= '0'; done <= '1'; err <= '1';      -- another card: never write the old one's data to it
                    elsif (req_rd = '1' or req_wr = '1') and done = '0' then
                        wr_now <= req_wr;
                        st     <= S_XFER;
                    end if;
                when S_XFER =>
                    d_seen <= '0';
                    if hc = '1' then k_arg <= lba; else k_arg <= lba(22 downto 0) & "000000000"; end if;
                    k_resp  <= R_CRC;
                    k_start <= '1';
                    if wr_now = '1' then k_idx <= "011000"; st <= S_WR_R;
                    else k_idx <= "010001"; st <= S_RD_R; end if;
                when S_RD_R =>
                    if sent = '1' then go_rd <= '1'; end if;         -- the data may come during the reply
                    if k_done = '1' then
                        if k_ok = '1' and (r_arg and R1_ERR) = x"00000000" then st <= S_DATA; else st <= S_XFER_BAD; end if;
                    end if;
                when S_WR_R =>
                    if k_done = '1' then
                        if k_ok = '1' and (r_arg and R1_ERR) = x"00000000" then go_wr <= '1'; st <= S_DATA;
                        else st <= S_XFER_BAD; end if;
                    end if;
                when S_DATA =>
                    if d_seen = '1' then
                        if d_seen_ok = '1' then again <= '0'; done <= '1'; err <= '0'; st <= S_READY;
                        else st <= S_XFER_BAD; end if;
                    end if;
                when S_XFER_BAD =>
                    d_abort   <= '1';
                    same_card <= '1';
                    if again = '1' then
                        again <= '0'; done <= '1'; err <= '1';
                    else
                        again <= '1';
                    end if;
                    st <= S_POWER;
            end case;
        end if;
    end process;
end architecture;
