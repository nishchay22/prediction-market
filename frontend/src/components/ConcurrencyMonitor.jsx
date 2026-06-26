export default function ConcurrencyMonitor({ data }) {
  if (!data) return null;

  const queueColor = data.queueDepth < 10 ? 'green' : data.queueDepth < 25 ? 'yellow' : 'red';
  const threadPct = (data.threadPool.active / data.threadPool.total) * 100;
  const dbPct = (data.dbConnections.active / data.dbConnections.poolSize) * 100;
  const queuePct = Math.min((data.queueDepth / 50) * 100, 100);

  return (
    <section className="monitor-panel">
      <h2 className="section-header">⚙️ System Internals</h2>
      <div className="monitor-grid">
        {/* Thread Pool */}
        <div className="monitor-metric glass-card" id="monitor-threads">
          <div className="monitor-metric-label">Thread Pool</div>
          <div className="monitor-metric-value">
            {data.threadPool.active} / {data.threadPool.total} Workers
          </div>
          <div className="monitor-bar">
            <div
              className="monitor-bar-fill green"
              style={{ width: `${threadPct}%` }}
            />
          </div>
        </div>

        {/* Queue Depth */}
        <div className="monitor-metric glass-card" id="monitor-queue">
          <div className="monitor-metric-label">Queue Depth</div>
          <div className="monitor-metric-value">{data.queueDepth} tasks</div>
          <div className="monitor-bar">
            <div
              className={`monitor-bar-fill ${queueColor}`}
              style={{ width: `${queuePct}%` }}
            />
          </div>
        </div>

        {/* Lock Status */}
        <div className="monitor-metric glass-card" id="monitor-locks">
          <div className="monitor-metric-label">Lock Status</div>
          <div className="monitor-metric-value">
            <span className="monitor-readers">
              {Array.from({ length: Math.min(data.lockStatus.readers, 12) }).map((_, i) => (
                <span key={i} className="monitor-dot active" />
              ))}
              <span style={{ marginLeft: '8px', fontSize: '0.8rem', color: 'var(--text-secondary)' }}>
                {data.lockStatus.readers} readers
              </span>
            </span>
          </div>
          <div className="monitor-metric-value" style={{ marginTop: '4px' }}>
            {data.lockStatus.writerActive ? (
              <span className="writer-warning">
                🔒 Writer ACTIVE
              </span>
            ) : (
              <span style={{ color: 'var(--text-muted)', fontSize: '0.85rem' }}>
                🔓 No writer lock
              </span>
            )}
          </div>
        </div>

        {/* DB Connections */}
        <div className="monitor-metric glass-card" id="monitor-db">
          <div className="monitor-metric-label">DB Connections</div>
          <div className="monitor-metric-value">
            {data.dbConnections.active} / {data.dbConnections.poolSize} Pool
          </div>
          <div className="monitor-bar">
            <div
              className={`monitor-bar-fill ${dbPct > 80 ? 'red' : dbPct > 50 ? 'yellow' : 'green'}`}
              style={{ width: `${dbPct}%` }}
            />
          </div>
        </div>

        {/* Trades/sec */}
        <div className="monitor-metric glass-card" id="monitor-tps">
          <div className="monitor-metric-label">Throughput</div>
          <div className="monitor-counter">{data.tradesPerSec}</div>
          <div style={{ fontSize: '0.75rem', color: 'var(--text-muted)', marginTop: '2px' }}>
            trades/sec
          </div>
        </div>
      </div>
    </section>
  );
}
