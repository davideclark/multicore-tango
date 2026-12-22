-- The SDRAM controller against a chip model with wire delays: random writes and reads, also straight after each other.
library ieee; use ieee.std_logic_1164.all; use ieee.numeric_std.all; use ieee.math_real.all;
entity sdram_tb is generic (DQ_PS : natural := 7300; ADDR_PS : natural := 6500; IN_PS : natural := 5000; OPS : natural := 6000); end;
architecture tb of sdram_tb is
  constant T : time := 10.416 ns;
  signal clk, cclk, rst, stall, cyc, we, ack : std_logic := '0';
  signal a : std_logic_vector(22 downto 0) := (others => '0');
  signal dw, dr : std_logic_vector(7 downto 0) := (others => '0');
  signal dq, dq_c, dq_out : std_logic_vector(31 downto 0) := (others => 'Z');
  signal ad, ad_c : std_logic_vector(10 downto 0); signal ba, ba_c : std_logic_vector(1 downto 0);
  signal dqm, dqm_c : std_logic_vector(3 downto 0);
  signal cs, ras, cas, wen : std_logic; signal cmd, cmd_c : std_logic_vector(3 downto 0);
  signal done : boolean := false;
begin
  clk <= not clk after T/2 when not done;
  cclk <= transport not clk after 3.7 ns;                       -- half a period later, plus the output buffer
  dut : entity work.sdramctl generic map (CLOCKSPEED => 96000000, T_CAS_EXTRA => 1, LANEBITS => 2, BANKBITS => 2, ROWBITS => 11, COLBITS => 8)
    port map (Clk => clk, sdram_DQ_io => dq, sdram_A_o => ad, sdram_BS_o => ba, sdram_CKE_o => open, sdram_nCS_o => cs, sdram_nRAS_o => ras,
      sdram_nCAS_o => cas, sdram_nWE_o => wen, sdram_DQM_o => dqm, ctl_rfsh_i => '0', ctl_reset_i => rst, ctl_stall_o => stall, ctl_cyc_i => cyc,
      ctl_we_i => we, ctl_A_i => a, ctl_D_wr_i => dw, ctl_D_rd_o => dr, ctl_ack_o => ack);
  cmd <= cs & ras & cas & wen;
  cmd_c <= transport cmd after 3.9 ns; dqm_c <= transport dqm after 3.9 ns;
  ad_c <= transport ad after ADDR_PS * 1 ps; ba_c <= transport ba after ADDR_PS * 1 ps;
  dq_c <= transport dq after DQ_PS * 1 ps;                      -- both drivers at once gives X, which is stored as wrong data
  dq <= transport dq_out after (IN_PS * 1 ps);
  chip : process (cclk)
    type mem_t is array (0 to 1023) of std_logic_vector(7 downto 0);
    variable m : mem_t := (others => x"00"); variable row : std_logic_vector(10 downto 0); variable bank : std_logic_vector(1 downto 0);
    variable w1, w2 : boolean := false; variable d1, d2 : std_logic_vector(31 downto 0); variable x : natural;
    impure function at(l : natural) return natural is     -- row bits 2..0, bank, column bits 2..0, lane
      variable v : unsigned(7 downto 0);
    begin v := unsigned(std_logic_vector'(row(2 downto 0) & bank & ad_c(2 downto 0))); return to_integer(v) * 4 + l; end;
  begin
    if rising_edge(cclk) then
      dq_out <= transport (others => 'Z') after 2.5 ns;
      if w2 then dq_out <= transport d2 after 6 ns, (31 downto 0 => 'Z') after T + 2.5 ns; end if;
      w2 := w1; d2 := d1; w1 := false;
      case cmd_c is
        when "0011" => row := ad_c; bank := ba_c;
          assert not is_x(ad_c) and ad_c'stable(1.5 ns) report "row not stable" severity failure;
        when "0101" => w2 := true; for l in 0 to 3 loop d2(l*8+7 downto l*8) := m(at(l)); end loop;
          assert ad_c'stable(1.5 ns) report "column not stable" severity failure;
        when "0100" =>
          for l in 0 to 3 loop if dqm_c(l) = '0' then
            if dq_c'stable(1.5 ns) then m(at(l)) := dq_c(l*8+7 downto l*8); else m(at(l)) := x"EE"; end if;
          end if; end loop;
        when others => null;
      end case;
    end if;
  end process;
  main : process
    type ref_t is array (0 to 1023) of std_logic_vector(7 downto 0);
    variable r : ref_t := (others => x"00"); variable s1, s2 : positive := 7; variable u : real; variable i, bad, reads : natural := 0;
    impure function rnd(n : natural) return natural is begin uniform(s1, s2, u); return integer(floor(u * real(n))); end;
  begin
    rst <= '1'; wait for 100 ns; wait until rising_edge(clk); rst <= '0';
    wait for 230 us; 
    for k in 1 to OPS loop
      i := rnd(1024);
      a <= (others => '0'); a(12 downto 10) <= std_logic_vector(to_unsigned(i/128, 3)); a(22 downto 21) <= std_logic_vector(to_unsigned((i/32) mod 4, 2));
      a(4 downto 0) <= std_logic_vector(to_unsigned(i mod 32, 5));
      if rnd(2) = 0 then we <= '1'; dw <= std_logic_vector(to_unsigned(rnd(256), 8)); else we <= '0'; end if;
      cyc <= '1'; 
      loop wait until rising_edge(clk); exit when stall = '0'; end loop;
      cyc <= '0';
      if we = '1' then r(i) := dw; else
        loop wait until rising_edge(clk); wait for 1 ns; exit when ack = '1'; end loop;
        reads := reads + 1; if dr /= r(i) then bad := bad + 1; end if;
      end if;
      if rnd(3) = 0 then for q in 0 to rnd(8) loop wait until rising_edge(clk); end loop; end if;
    end loop;
    report "RESULT reads " & integer'image(reads) & " wrong " & integer'image(bad); done <= true; wait;
  end process;
end;
