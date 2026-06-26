import { useState, useEffect, useCallback } from 'react';
import MarketDashboard from './components/MarketDashboard.jsx';
import OrderBook from './components/OrderBook.jsx';
import TradePanel from './components/TradePanel.jsx';
import TradeHistory from './components/TradeHistory.jsx';
import ConcurrencyMonitor from './components/ConcurrencyMonitor.jsx';
import CreateMarket from './components/CreateMarket.jsx';
import { useWebSocket } from './hooks/useWebSocket.js';
import {
  MOCK_MARKETS,
  MOCK_ORDERBOOK,
  MOCK_TRADES,
  generateMockMonitorData
} from './data/mockData.js';

export default function App() {
  // Core state
  const [markets, setMarkets] = useState(() => MOCK_MARKETS.map(m => ({
    ...m,
    yes_pool: m.yes_price * 1000,
    no_pool: m.no_price * 1000
  })));
  const [selectedMarket, setSelectedMarket] = useState(null);
  const [orderbook, setOrderbook] = useState(MOCK_ORDERBOOK);
  const [trades, setTrades] = useState(MOCK_TRADES);
  const [monitorData, setMonitorData] = useState(generateMockMonitorData());
  const [showCreateModal, setShowCreateModal] = useState(false);

  // Mock user
  const [user] = useState({ id: 1, balance: 10000 });
  const [userBalance, setUserBalance] = useState(10000);

  // WebSocket connection
  const { connected, error: wsError } = useWebSocket();

  // Simulate live monitor data updates every 500ms
  useEffect(() => {
    const interval = setInterval(() => {
      setMonitorData(generateMockMonitorData());
    }, 500);
    return () => clearInterval(interval);
  }, []);

  // Simulate live trade feed - add a random trade every 3-8 seconds
  useEffect(() => {
    const addRandomTrade = () => {
      const sides = ['YES', 'NO'];
      const side = sides[Math.floor(Math.random() * 2)];
      const marketIds = markets.filter(m => m.state === 'OPEN').map(m => m.id);
      if (marketIds.length === 0) return;
      const marketId = marketIds[Math.floor(Math.random() * marketIds.length)];
      const market = markets.find(m => m.id === marketId);
      const basePrice = side === 'YES' ? market.yes_price : market.no_price;
      const price = Math.max(1, Math.min(99, basePrice + Math.floor(Math.random() * 7) - 3));
      const quantity = Math.floor(Math.random() * 200) + 10;

      const newTrade = {
        id: Date.now(),
        market_id: marketId,
        side,
        price,
        quantity,
        timestamp: new Date().toISOString(),
        user_id: Math.floor(Math.random() * 5) + 1
      };

      setTrades(prev => [newTrade, ...prev].slice(0, 50));
    };

    const scheduleNext = () => {
      const delay = 3000 + Math.random() * 5000;
      return setTimeout(() => {
        addRandomTrade();
        timerRef = scheduleNext();
      }, delay);
    };

    let timerRef = scheduleNext();
    return () => clearTimeout(timerRef);
  }, [markets]);

  // Simulate orderbook updates every 1 second with small changes
  useEffect(() => {
    const interval = setInterval(() => {
      setOrderbook(prev => {
        const jitter = () => Math.floor(Math.random() * 60) - 30;
        return {
          bids: prev.bids.map(b => ({
            ...b,
            quantity: Math.max(10, b.quantity + jitter())
          })),
          asks: prev.asks.map(a => ({
            ...a,
            quantity: Math.max(10, a.quantity + jitter())
          }))
        };
      });
    }, 1000);
    return () => clearInterval(interval);
  }, []);

  // Try to fetch from real backend (fails gracefully, uses mock data)
  useEffect(() => {
    const fetchMarkets = async () => {
      try {
        const res = await fetch('http://localhost:8080/api/markets');
        if (res.ok) {
          const data = await res.json();
          if (Array.isArray(data) && data.length > 0) {
            setMarkets(data);
          }
        }
      } catch {
        // Use mock data - already set
      }
    };

    const fetchTrades = async () => {
      try {
        const res = await fetch('http://localhost:8080/api/recent-trades');
        if (res.ok) {
          const data = await res.json();
          if (Array.isArray(data) && data.length > 0) {
            setTrades(data);
          }
        }
      } catch {
        // Use mock data
      }
    };

    fetchMarkets();
    fetchTrades();
  }, []);

  // Fetch orderbook when market changes
  useEffect(() => {
    if (!selectedMarket) return;
    const fetchOrderbook = async () => {
      try {
        const res = await fetch(`http://localhost:8080/api/markets/${selectedMarket.id}/orderbook`);
        if (res.ok) {
          const data = await res.json();
          setOrderbook(data);
        }
      } catch {
        // Use mock orderbook
        setOrderbook(MOCK_ORDERBOOK);
      }
    };
    fetchOrderbook();
  }, [selectedMarket]);

  const handleSelectMarket = useCallback((market) => {
    setSelectedMarket(market);
  }, []);

  const handlePlaceOrder = useCallback(async (order) => {
    try {
      const res = await fetch('http://localhost:8080/api/orders', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(order)
      });
      if (res.ok) {
        const cost = (order.price_cents * order.quantity) / 100;
        setUserBalance(prev => prev - cost);
      }
    } catch {
      // Simulate order placement locally
      const cost = (order.price_cents * order.quantity) / 100;
      setUserBalance(prev => prev - cost);

      // Add to trade history
      const newTrade = {
        id: Date.now(),
        market_id: order.market_id,
        side: order.side,
        price: order.price_cents,
        quantity: order.quantity,
        timestamp: new Date().toISOString(),
        user_id: user.id
      };
      setTrades(prev => [newTrade, ...prev].slice(0, 50));

      // Update market volume and simulate pari-mutuel pool pricing
      setMarkets(prev => prev.map(m => {
        if (m.id === order.market_id) {
          const wagerCents = order.price_cents * order.quantity;
          
          let newYesPool = m.yes_pool || (m.yes_price * 1000);
          let newNoPool = m.no_pool || (m.no_price * 1000);

          if (order.side === 'YES') {
            newYesPool += wagerCents;
          } else {
            newNoPool += wagerCents;
          }

          let newYesPrice = m.yes_price;
          
          if (m.state === 'IPO') {
            // During IPO: Price is strictly determined by highest bid
            if (order.side === 'YES' && order.price_cents > m.yes_price) {
              newYesPrice = order.price_cents;
            } else if (order.side === 'NO' && order.price_cents > m.no_price) {
              newYesPrice = 100 - order.price_cents;
            }
          } else {
            // During OPEN: Price is determined by Pari-Mutuel pool math
            const totalPool = newYesPool + newNoPool;
            newYesPrice = Math.max(1, Math.min(99, Math.round((newYesPool / totalPool) * 100)));
          }

          const updatedMarket = {
            ...m,
            volume: m.volume + (wagerCents / 100),
            yes_pool: newYesPool,
            no_pool: newNoPool,
            yes_price: newYesPrice,
            no_price: 100 - newYesPrice
          };
          // Also update selectedMarket if it's the one being traded
          setSelectedMarket(curr => curr && curr.id === order.market_id ? updatedMarket : curr);
          return updatedMarket;
        }
        return m;
      }));
    }
  }, [user.id]);

  const handleCreateMarket = useCallback(async (marketData) => {
    try {
      const res = await fetch('http://localhost:8080/api/markets', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(marketData)
      });
      if (res.ok) {
        const newMarket = await res.json();
        setMarkets(prev => [...prev, newMarket]);
      }
    } catch {
      // Create locally with mock data
      const newMarket = {
        id: Date.now(),
        title: marketData.title,
        description: marketData.description,
        state: 'IPO',
        yes_price: marketData.initial_yes_price,
        no_price: 100 - marketData.initial_yes_price,
        yes_pool: marketData.initial_yes_price, // Seed pool
        no_pool: 100 - marketData.initial_yes_price, // Seed pool
        volume: 100, // Seed volume ($100)
        ipo_end_time: new Date(Date.now() + marketData.ipo_duration_secs * 1000).toISOString(),
        created_at: new Date().toISOString(),
        creator_id: marketData.creator_id
      };
      setMarkets(prev => [...prev, newMarket]);
    }
  }, []);

  const handleResolveMarket = useCallback((marketId, winningSide) => {
    setMarkets(prev => prev.map(m => {
      if (m.id === marketId) {
        if (winningSide === 'OPEN') {
          // Transition IPO -> OPEN. Re-seed pari-mutuel pools to match the final IPO highest bid.
          return {
            ...m,
            state: 'OPEN',
            yes_pool: m.yes_price * 1000,
            no_pool: m.no_price * 1000
          };
        }
        return {
          ...m,
          state: winningSide === 'YES' ? 'RESOLVED_YES' : 'RESOLVED_NO'
        };
      }
      return m;
    }));
    if (selectedMarket && selectedMarket.id === marketId) {
      setSelectedMarket(prev => {
        if (winningSide === 'OPEN') {
          return { ...prev, state: 'OPEN', yes_pool: prev.yes_price * 1000, no_pool: prev.no_price * 1000 };
        }
        return { ...prev, state: winningSide === 'YES' ? 'RESOLVED_YES' : 'RESOLVED_NO' };
      });
    }
  }, [selectedMarket]);

  return (
    <div className="app">
      {/* Header */}
      <header className="header">
        <div className="header-left">
          <h1 className="header-logo" id="app-logo">PredictX</h1>
          <span className="header-tagline">Prediction Markets</span>
        </div>
        <div className="header-actions">
          <div className="connection-indicator" id="ws-status">
            <span className={`connection-dot ${connected ? 'connected' : 'disconnected'}`} />
            <span>{connected ? 'Live' : 'Offline'}</span>
          </div>
          <div className="header-balance" id="user-balance">
            <span className="balance-label">Balance</span>
            <span className="balance-value">${userBalance.toFixed(2)}</span>
          </div>
          <button
            id="create-market-btn"
            className="btn-primary"
            onClick={() => setShowCreateModal(true)}
          >
            + Create Market
          </button>
        </div>
      </header>

      {/* Main Layout */}
      <main className="main-layout">
        {/* Left Column - Markets */}
        <aside className="column-left">
          <MarketDashboard
            markets={markets}
            selectedMarket={selectedMarket}
            onSelectMarket={handleSelectMarket}
            currentUser={user}
            onResolveMarket={handleResolveMarket}
          />
        </aside>

        {/* Center Column - Order Book + Trade Panel */}
        <div className="column-center">
          <OrderBook orderbook={orderbook} market={selectedMarket} />
          <TradePanel
            market={selectedMarket}
            onPlaceOrder={handlePlaceOrder}
            userBalance={userBalance}
          />
        </div>

        {/* Right Column - Trade History + Monitor */}
        <aside className="column-right">
          <TradeHistory trades={trades} />
          <ConcurrencyMonitor data={monitorData} />
        </aside>
      </main>

      {/* Create Market Modal */}
      <CreateMarket
        isOpen={showCreateModal}
        onClose={() => setShowCreateModal(false)}
        onCreateMarket={handleCreateMarket}
      />
    </div>
  );
}
