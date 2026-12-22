-- spi_card_port.vhd: the bit level of the pretended SPI card, in the clock of the core's own SPI port (both ends then
-- change on the same clock: no synchroniser, and MISO is right at 8 MHz). Bytes cross to the bridge's clock by a toggle.
-- SPI mode 0: MOSI is taken on the rising edge, MISO changes after the falling edge.

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity spi_card_port is
    port (
        clk     : in  std_logic;                       -- the clock that drives cs, sclk and mosi
        cs      : in  std_logic;
        sclk    : in  std_logic;
        mosi    : in  std_logic;
        miso    : out std_logic;
        rx      : out std_logic_vector(7 downto 0);    -- stays for at least a byte time
        rx_tog  : out std_logic;                       -- changes with every byte, at its 8th rising edge
        tx      : in  std_logic_vector(7 downto 0)     -- the next byte: changes after that byte's last falling edge,
    );                                                 -- well before the next rising one
end entity;

architecture rtl of spi_card_port is
    signal sclk_d : std_logic := '0';
    signal n      : unsigned(2 downto 0) := (others => '0');
    signal sh     : std_logic_vector(6 downto 0) := (others => '1');
    signal rx_r   : std_logic_vector(7 downto 0) := x"FF";
    signal tog    : std_logic := '0';
begin
    process(clk)
    begin
        if rising_edge(clk) then
            sclk_d <= sclk;
            if cs = '1' then
                n <= (others => '0');
            elsif sclk = '1' and sclk_d = '0' then
                sh <= sh(5 downto 0) & mosi;
                if n = 7 then
                    rx_r <= sh & mosi;
                    tog  <= not tog;
                end if;
            elsif sclk = '0' and sclk_d = '1' then
                n <= n + 1;
            end if;
        end if;
    end process;
    miso   <= tx(7 - to_integer(n)) when cs = '0' else '1';
    rx     <= rx_r;
    rx_tog <= tog;
end architecture;
