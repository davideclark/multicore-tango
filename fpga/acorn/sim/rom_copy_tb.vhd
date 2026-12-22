-- Runs hoglet67's real ROM loader (bootstrap.vhd, spi_flash.vhd) against a model of the flash chip and writes the memory
-- it leaves to a file. rom_layout.py runs it for today's layout and for a packed one, and compares.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity rom_copy_tb is
    generic (IMAGE, RESULT, ROM_MAP_HEX : string; START, LENGTH : natural);
end;

architecture sim of rom_copy_tb is
    type bytes is array (natural range <>) of character;
    type bytefile is file of character;
    signal clock : std_logic := '0';
    signal reset_n : std_logic := '0';
    signal busy, stb, noe, nwe, nwe_long, ncs, fcs, fsi, fck : std_logic;
    signal fso : std_logic := '1';
    signal a : std_logic_vector(18 downto 0);
    signal d : std_logic_vector(7 downto 0);
    signal rom_map : std_logic_vector(63 downto 0);
    signal done : boolean := false;
begin
    clock <= not clock after 5 ns when not done;
    reset_n <= '1' after 100 ns;

    dut : entity work.bootstrap port map (
        clock => clock, powerup_reset_n => reset_n, bootstrap_busy => busy,
        user_address => std_logic_vector(to_unsigned(START, 24)), user_length => std_logic_vector(to_unsigned(LENGTH, 24)),
        user_rom_map => rom_map,
        RAM_nOE => '1', RAM_nWE => '1', RAM_nCS => '1', RAM_A => (others => '0'), RAM_Din => x"00", RAM_Dout => open,
        SRAM_A_stb => stb, SRAM_nOE => noe, SRAM_nWE => nwe, SRAM_nWE_long => nwe_long, SRAM_nCS => ncs, SRAM_A => a,
        SRAM_D_in => x"00", SRAM_D_out => d,
        FLASH_CS => fcs, FLASH_SI => fsi, FLASH_CK => fck, FLASH_SO => fso);

    memory : process
        type ram_t is array (0 to 16#7FFFF#) of character;
        type ram_p is access ram_t;
        variable ram : ram_p := new ram_t'(others => character'val(16#AA#));
        file f : bytefile;
    begin
        wait until rising_edge(clock);
        if reset_n = '1' and nwe = '0' and ncs = '0' then
            ram(to_integer(unsigned(a))) := character'val(to_integer(unsigned(d)));
        end if;
        if reset_n = '1' and busy = '0' and now > 1 us then
            file_open(f, RESULT, write_mode);
            for i in ram'range loop
                write(f, ram(i));
            end loop;
            file_close(f);
            done <= true;
            wait;
        end if;
    end process;

    flash : process
        type rom_t is array (0 to 16#FFFFF#) of character;
        type rom_p is access rom_t;
        variable rom : rom_p := new rom_t'(others => character'val(16#EE#));
        file f : bytefile;
        variable cmd : std_logic_vector(39 downto 0);
        variable n, at : natural := 0;
        variable cur : std_logic_vector(7 downto 0);
    begin
        file_open(f, IMAGE, read_mode);
        for i in rom'range loop
            exit when endfile(f);
            read(f, rom(i));
        end loop;
        file_close(f);
        loop
            wait on fck, fcs;
            if fcs = '1' then
                n := 0;
            elsif rising_edge(fck) then
                if n < 40 then
                    cmd := cmd(38 downto 0) & fsi;
                end if;
                n := n + 1;
                if n = 40 then
                    assert cmd(39 downto 32) = x"0B" report "not a fast read" severity failure;
                    at := to_integer(unsigned(cmd(31 downto 8)));
                end if;
            elsif falling_edge(fck) and n >= 40 then
                if (n - 40) mod 8 = 0 then
                    cur := std_logic_vector(to_unsigned(character'pos(rom((at + (n - 40) / 8) mod 16#100000#)), 8));
                end if;
                fso <= cur(7 - (n - 40) mod 8);
            end if;
        end loop;
    end process;

    map_bits : process
        variable v : natural;
    begin
        for i in 1 to 16 loop           -- 16 hex digits, the last is for the first block
            v := character'pos(ROM_MAP_HEX(i));
            v := v - 48 when v < 58 else v - 55;
            rom_map(67 - 4 * i downto 64 - 4 * i) <= std_logic_vector(to_unsigned(v, 4));
        end loop;
        wait;
    end process;
end;
