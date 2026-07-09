// Python bindings for the matching engine (module name: pyorderbook).
//
// The intent: strategy research and visualization happen in Python, the
// hot path stays in C++. This is the standard split on real quant desks.

#include "orderbook/order_book.hpp"

#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

#include <sstream>

namespace py = pybind11;
using namespace ob;

PYBIND11_MODULE(pyorderbook, m) {
    m.doc() = "C++ price-time priority limit order book / matching engine";

    py::enum_<Side>(m, "Side")
        .value("BUY", Side::Buy)
        .value("SELL", Side::Sell);

    py::class_<Trade>(m, "Trade")
        .def_readonly("maker_id", &Trade::maker_id)
        .def_readonly("taker_id", &Trade::taker_id)
        .def_readonly("price", &Trade::price)
        .def_readonly("qty", &Trade::qty)
        .def_readonly("seq", &Trade::seq)
        .def("__repr__", [](const Trade& t) {
            std::ostringstream os;
            os << "Trade(maker=" << t.maker_id << ", taker=" << t.taker_id
               << ", price=" << t.price << ", qty=" << t.qty << ")";
            return os.str();
        });

    py::class_<LevelInfo>(m, "LevelInfo")
        .def_readonly("price", &LevelInfo::price)
        .def_readonly("qty", &LevelInfo::qty)
        .def_readonly("order_count", &LevelInfo::order_count)
        .def("__repr__", [](const LevelInfo& l) {
            std::ostringstream os;
            os << "LevelInfo(price=" << l.price << ", qty=" << l.qty
               << ", orders=" << l.order_count << ")";
            return os.str();
        });

    py::class_<OrderBook::Stats>(m, "Stats")
        .def_readonly("orders_accepted", &OrderBook::Stats::orders_accepted)
        .def_readonly("orders_rejected", &OrderBook::Stats::orders_rejected)
        .def_readonly("orders_cancelled", &OrderBook::Stats::orders_cancelled)
        .def_readonly("trade_count", &OrderBook::Stats::trade_count)
        .def_readonly("volume", &OrderBook::Stats::volume);

    py::class_<OrderBook>(m, "OrderBook")
        .def(py::init<>())
        .def("add_limit", &OrderBook::add_limit,
             py::arg("id"), py::arg("side"), py::arg("price"), py::arg("qty"),
             "Submit a limit order; returns list of trades. Remainder rests.")
        .def("add_market", &OrderBook::add_market,
             py::arg("id"), py::arg("side"), py::arg("qty"),
             "Submit a market order; unfilled remainder is discarded.")
        .def("add_ioc", &OrderBook::add_ioc,
             py::arg("id"), py::arg("side"), py::arg("price"), py::arg("qty"),
             "Immediate-or-cancel limit order.")
        .def("cancel", &OrderBook::cancel, py::arg("id"))
        .def("replace",
             [](OrderBook& b, OrderId id, Price px, Quantity qty) {
                 std::vector<Trade> trades;
                 const bool ok = b.replace(id, px, qty, trades);
                 return py::make_tuple(ok, trades);
             },
             py::arg("id"), py::arg("new_price"), py::arg("new_qty"),
             "Cancel/replace (loses time priority). Returns (ok, trades).")
        .def("best_bid", &OrderBook::best_bid)
        .def("best_ask", &OrderBook::best_ask)
        .def("spread", &OrderBook::spread)
        .def("qty_at", &OrderBook::qty_at, py::arg("side"), py::arg("price"))
        .def("depth", &OrderBook::depth, py::arg("side"), py::arg("levels"))
        .def_property_readonly("open_orders", &OrderBook::open_orders)
        .def_property_readonly("stats", &OrderBook::stats);
}
