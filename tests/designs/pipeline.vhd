-- Registers without a reset or initial values, and ports with weak values and several drivers
library ieee;
use ieee.std_logic_1164.all;

entity pipeline is
    generic (STAGES : positive := 1);
    port (
        clk        : in  std_logic;
        d          : in  std_logic;
        q          : out std_logic;
        weak_value : out std_logic
    );
end entity;

architecture rtl of pipeline is
    signal registers : std_logic_vector(1 to STAGES);
begin
    q <= registers(STAGES);
    weak_value <= 'H' when d = '1' else 'L';

    process (clk)
    begin
        if rising_edge(clk) then
            registers(1) <= d;
            for i in 2 to STAGES loop
                registers(i) <= registers(i - 1);
            end loop;
        end if;
    end process;
end architecture;
