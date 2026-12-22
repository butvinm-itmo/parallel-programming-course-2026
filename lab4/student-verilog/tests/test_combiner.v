`default_nettype none
module test_combiner;
    reg clk = 0, rx = 1;
    wire tx;
    wire [5:0] led_n;
    always #1 clk = ~clk;
    combiner dut(clk, rx, tx, led_n);

    // Independent serial timing: 27 MHz / 460800 baud is 58.59 clocks/bit.
    task send(input [7:0] data);
        integer i;
        begin
            rx = 0;
            #117;
            for (i = 0; i < 8; i = i + 1) begin
                rx = data[i];
                #117;
            end
            rx = 1;
            #117;
        end
    endtask

    task check_frame(input string rows, input [511:0] expected);
        integer i, j;
        reg [519:0] result;
        begin
            send(2);
            for (i = 0; i < rows.len(); i = i + 1)
                send(rows[i]);
            // The FPGA can respond as soon as it samples the last stop bit.
            fork
                send(3);
            join_none

            for (i = 0; i < 65; i = i + 1) begin
                @(negedge tx);
                #176;
                for (j = 0; j < 8; j = j + 1) begin
                    result[8*i+j] = tx;
                    #117;
                end
                if (tx !== 1) $fatal(1, "Missing UART stop bit");
            end
            if (result !== {expected, 8'ha5})
                $fatal(1, "Incorrect response %h", result);
            #300;
        end
    endtask

    task check_leds(input [5:0] expected);
        integer on_cycles;
        begin
            on_cycles = 0;
            repeat (4096) begin
                @(negedge clk);
                if (~led_n === expected)
                    on_cycles = on_cycles + 1;
                else if (led_n !== 6'b111111)
                    $fatal(1, "Bad LED count");
            end
            if (on_cycles != 256) $fatal(1, "Bad LED duty cycle: %0d/4096", on_cycles);
        end
    endtask

    initial begin
        #2000;
        check_frame("a,books,500,PAID|b,books,12,PAID|c,toys,400,PENDING|d,electronics,25,PAID|",
                    {320'd0, 64'd25, 64'd0, 64'd512});
        check_leds(6'd1);
        check_frame("x,beauty,5000000000,PAID|y,books,40,CANCELLED|",
                    {64'd5000000000, 448'd0});
        check_leds(6'd2);
        $display("PASS: UART framing, CSV parsing, 64-bit totals, filtering, chunk reset, LED PWM");
        $finish;
    end

    initial #1000000 $fatal(1, "UART timeout");
endmodule
`default_nettype wire
