`default_nettype none

// 8N1 with a two-flop input synchronizer and mid-bit sampling.
module uart_rx #(parameter integer DIV = 59) (
    input wire clk, input wire rx,
    output reg [7:0] data, output reg valid
);
    reg [1:0] sync = 2'b11;
    reg [3:0] phase = 0;
    reg [15:0] ticks = 0;
    reg [7:0] shift;

    always @(posedge clk) begin
        sync <= {sync[0], rx};
        valid <= 0;

        if (phase == 0) begin
            if (!sync[1]) begin
                phase <= 1;
                ticks <= DIV/2 - 1;
            end
        end else if (ticks != 0) begin
            ticks <= ticks - 1'b1;
        end else begin
            ticks <= DIV - 1;
            phase <= phase + 1'b1;

            if (phase == 1) begin
                if (sync[1])
                    phase <= 0;
            end else if (phase == 10) begin
                data <= shift;
                valid <= sync[1];
                phase <= 0;
            end else begin
                shift <= {sync[1], shift[7:1]};
            end
        end
    end
endmodule

module uart_tx #(parameter integer DIV = 59) (
    input wire clk, output wire tx,
    input wire [7:0] data, input wire valid, output wire ready
);
    reg [9:0] shift = 10'h3ff;
    reg [3:0] remaining = 0;
    reg [15:0] ticks = 0;
    assign tx = shift[0];
    assign ready = remaining == 0;

    always @(posedge clk) begin
        if (ready) begin
            if (valid) begin
                shift <= {1'b1, data, 1'b0};
                remaining <= 10;
                ticks <= DIV - 1;
            end
        end else if (ticks != 0) begin
            ticks <= ticks - 1'b1;
        end else begin
            shift <= {1'b1, shift[9:1]};
            remaining <= remaining - 1'b1;
            ticks <= DIV - 1;
        end
    end
endmodule

`default_nettype wire
