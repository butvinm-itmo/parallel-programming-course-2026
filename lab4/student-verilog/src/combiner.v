`default_nettype none

// Level 2 of the course harness. One frame contains clean CSV rows.
// STX clears the running totals. Each row, including the last, ends in '|'.
// ETX requests 0xA5 followed by eight little-endian 64-bit totals.
module combiner #(parameter integer DIV = 59) (
    input wire clk, input wire rx, output wire tx,
    output wire [5:0] led_n
);
    wire [7:0] ch;
    wire received, ready;
    uart_rx #(DIV) receiver(clk, rx, ch, received);

    reg [1:0] field = 0;
    reg [87:0] category = 0;
    reg [63:0] amount = 0;
    reg [63:0] status = 0;

    // Active-low LEDs, 1/16 duty cycle at 27 MHz / 4096 (~6.6 kHz).
    reg [5:0] chunks = 0;
    reg [11:0] pwm = 0;
    always @(posedge clk)
        pwm <= pwm + 1'b1;

    assign led_n = (pwm < 12'd256) ? ~chunks : 6'b111111;

    wire clear = received && ch == 8'h02;
    wire row_end = received && ch == "|";
    wire finish = received && ch == 8'h03;

    always @(posedge clk) begin
        if (clear || row_end) begin
            field <= 0;
            category <= 0;
            amount <= 0;
            status <= 0;
        end else if (received) begin
            if (ch == ",")
                field <= field + 1'b1;
            else case (field)
                1: category <= {category[79:0], ch};
                2: amount <= (amount << 3) + (amount << 1) + ch[3:0];
                3: status <= {status[55:0], ch};
            endcase
        end
    end

    // Independent lanes use the same order as harness.CATEGORIES.
    wire [7:0] match;
    assign match[0] = category == "books";
    assign match[1] = category == "toys";
    assign match[2] = category == "electronics";
    assign match[3] = category == "groceries";
    assign match[4] = category == "clothing";
    assign match[5] = category == "home";
    assign match[6] = category == "sports";
    assign match[7] = category == "beauty";

    wire [511:0] totals;
    genvar i;
    generate for (i = 0; i < 8; i = i + 1) begin: lanes
        reg [63:0] sum;
        always @(posedge clk) begin
            if (clear)
                sum <= 0;
            else if (row_end && field == 3 && status == "PAID" && match[i])
                sum <= sum + amount;
        end
        assign totals[i*64 +: 64] = sum;
    end endgenerate

    reg [6:0] remaining = 0;
    reg [519:0] response;
    uart_tx #(DIV) sender(clk, tx, response[7:0], remaining != 0, ready);

    always @(posedge clk) begin
        if (finish) begin
            chunks <= chunks + 1'b1;
            response <= {totals, 8'ha5};
            remaining <= 65;
        end else if (ready && remaining != 0) begin
            response <= response >> 8;
            remaining <= remaining - 1'b1;
        end
    end
endmodule

`default_nettype wire
