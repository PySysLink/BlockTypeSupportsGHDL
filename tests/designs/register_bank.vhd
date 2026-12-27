-- The first design of the tests: scalar and vector ports, and a synchronous reset
library ieee;
use ieee.std_logic_1164.all;

entity register_bank is
    port (
        clk      : in  std_logic;
        rst      : in  std_logic;
        enable   : in  boolean;
        data_in  : in  std_logic_vector(3 downto 0);
        done     : out boolean;
        data_out : out std_logic_vector(3 downto 0);
        parity   : out std_logic -- It does not depend on the clock
    );
end entity;

architecture rtl of register_bank is
    signal data_register : std_logic_vector(3 downto 0) := (others => '1');
    signal done_register : boolean := true;
begin
    data_out <= data_register;
    done <= done_register;
    parity <= data_in(3) xor data_in(2) xor data_in(1) xor data_in(0);

    process (clk)
    begin
        if rising_edge(clk) then
            if rst = '1' then
                data_register <= (others => '0');
                done_register <= false;
            elsif enable then
                data_register <= data_in;
                done_register <= true;
            else
                done_register <= false;
            end if;
        end if;
    end process;
end architecture;
