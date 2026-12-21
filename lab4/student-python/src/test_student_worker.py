import unittest
from unittest.mock import call, create_autospec

from broker import Broker, Chunk, Record
import student_worker as worker


class WorkerTests(unittest.IsolatedAsyncioTestCase):
    def test_amount_bounds(self) -> None:
        for value in (0, 2**63 - 1):
            row = f"id,books,000{value},PAID"
            self.assertEqual(worker.parse_order(row), ("id", "books", value, "PAID"))
        for amount in ("", " 1", "1 ", "1.5", "-1", "+1", "1_0", "１２", str(2**63), "9" * 5000):
            with self.subTest(amount=amount):
                self.assertIsNone(worker.parse_order(f"id,books,{amount},PAID"))

    async def test_validation_precedes_filtering_and_ack(self) -> None:
        broker = create_autospec(Broker, instance=True)
        invalid = [" ,books,2,PAID", "id, ,2,PAID", "id,books,2", "id,books,2,PAID,",
                   "id,books,2,paid", "id,books,-1,PENDING"]
        rows = invalid + ["a,books,2,PENDING", "b,books,3,CANCELLED",
                          "c,books,5,PAID", "d,books,7,PAID"]
        await worker.map(Chunk("tag", "chunk", rows), 1, 3, broker)
        self.assertEqual(broker.mock_calls, [
            *(call.dlq(row) for row in invalid),
            call.append(0, "chunk:books", "books", 12),
            call.ack("tag"),
        ])

    async def test_duplicate_only_batch_still_advances_offset(self) -> None:
        broker = create_autospec(Broker, instance=True)
        broker.offset.return_value = 0
        broker.read.side_effect = [
            [Record(0, "a:books", "books", 10)],
            [],
            [Record(1, "a:books", "books", 10)],
            [Record(2, "b:books", "books", 10)],
            None,
        ]
        await worker.reduce(0, 4, broker)
        self.assertEqual(broker.read.await_args_list, [call(0, i) for i in (0, 1, 1, 2, 3)])
        self.assertEqual(broker.commit.await_args_list, [call(0, i) for i in (1, 2, 3)])
        broker.result.assert_awaited_once_with(0, "books", 20)
