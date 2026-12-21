`default_nettype none

// Standalone board bring-up. No external peripherals required.
module top #(
    parameter integer HALF_PERIOD = 13_500_000
) (
    input  wire clk,
    output wire led_n
);
    localparam integer WIDTH = HALF_PERIOD > 1 ? $clog2(HALF_PERIOD) : 1;
    reg [WIDTH-1:0] count = 0;
    reg led_on = 0;

    always @(posedge clk) begin
        if (count == HALF_PERIOD - 1) begin
            count <= 0;
            led_on <= ~led_on;
        end else begin
            count <= count + 1'b1;
        end
    end

    assign led_n = ~led_on;
endmodule

`default_nettype wire
