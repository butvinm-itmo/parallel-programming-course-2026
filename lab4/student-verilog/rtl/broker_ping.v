`default_nettype none

// One Level 0 exchange per reset. A byte transfers on valid && ready.
module broker_ping (
    input  wire       clk,
    input  wire       reset,

    output wire [7:0] tx_data,
    output wire       tx_valid,
    input  wire       tx_ready,

    input  wire [7:0] rx_data,
    input  wire       rx_valid,
    output wire       rx_ready,

    output wire       done,
    output wire       error
);
    localparam [1:0] SEND = 0, RECEIVE = 1, PASS = 2, FAIL = 3;
    localparam [39:0] REQUEST = {"PING", 8'h0a};
    localparam [39:0] REPLY   = {"PONG", 8'h0a};

    reg [1:0] state;
    reg [2:0] index;

    assign tx_data  = REQUEST[39 - index*8 -: 8];
    assign tx_valid = !reset && state == SEND;
    assign rx_ready = !reset && state == RECEIVE;
    assign done     = state == PASS || state == FAIL;
    assign error    = state == FAIL;

    always @(posedge clk) begin
        if (reset) begin
            state <= SEND;
            index <= 0;
        end else if (tx_valid && tx_ready) begin
            if (index == 4) begin
                state <= RECEIVE;
                index <= 0;
            end else begin
                index <= index + 1'b1;
            end
        end else if (rx_valid && rx_ready) begin
            if (rx_data != REPLY[39 - index*8 -: 8])
                state <= FAIL;
            else if (index == 4)
                state <= PASS;
            else
                index <= index + 1'b1;
        end
    end
endmodule

`default_nettype wire
