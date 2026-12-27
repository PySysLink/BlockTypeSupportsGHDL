-- Numeric ports, a generic, and an asynchronous reset that is active at low level
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity accumulator is
    generic (WIDTH : positive := 8);
    port (
        clk       : in  std_logic;
        rst_n     : in  std_logic;
        increment : in  signed(WIDTH - 1 downto 0);
        gain      : in  unsigned(3 downto 0);
        offset    : in  integer range -100 to 100;
        total     : out signed(WIDTH - 1 downto 0);
        count     : out unsigned(2 downto 0);
        shifted   : out integer
    );
end entity;

architecture rtl of accumulator is
    signal total_register : signed(WIDTH - 1 downto 0);
    signal count_register : unsigned(2 downto 0);
begin
    total <= total_register;
    count <= count_register;

    process (clk, rst_n)
    begin
        if rst_n = '0' then
            total_register <= (others => '0');
            count_register <= (others => '0');
            shifted <= 0;
        elsif rising_edge(clk) then
            total_register <= resize(total_register + increment * signed('0' & gain), WIDTH);
            count_register <= count_register + 1;
            shifted <= to_integer(increment) + offset;
        end if;
    end process;
end architecture;
