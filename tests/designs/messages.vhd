-- Prints a lot of messages when verbose is 1, and fails when fail is 1
entity messages is
    port (
        clk     : in  bit;
        verbose : in  bit;
        fail    : in  bit;
        wide    : in  bit_vector(63 downto 0);
        number  : out real
    );
end entity;

architecture test of messages is
begin
    process (clk)
    begin
        if clk'event and clk = '1' then
            if verbose = '1' then
                for i in 1 to 5000 loop
                    report "message number " & integer'image(i);
                end loop;
            end if;
            assert fail = '0' report "the design failed" severity failure;
        end if;
    end process;
end architecture;
