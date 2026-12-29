#include "Audio/AudioEventQueue.h"

#include <atomic>
#include <iostream>
#include <thread>

namespace
{

constexpr const char *kTestName = "audio_event_queue_test";

void Expect(bool cond, const char *msg)
{
  if (!cond)
  {
    std::cerr << kTestName << " FAIL: " << msg << "\n";
    std::exit(1);
  }
}

} // namespace

int main()
{
  {
    cutum::UAudioEventQueue emptyQueue(0);
    Expect(emptyQueue.Capacity() == 0, "zero capacity");
    cutum::UAudioEvent e;
    emptyQueue.Post(e);
    std::vector<cutum::UAudioEvent> out;
    Expect(!emptyQueue.DrainWait(out, 0), "zero capacity drain stays empty");
    Expect(emptyQueue.DiscardedOverflow() == 0, "zero capacity no overflow count");
  }

  cutum::UAudioEventQueue queue(4);
  Expect(queue.Capacity() == 4, "capacity");
  Expect(queue.DiscardedOverflow() == 0, "no overflow at start");

  cutum::UAudioEvent event;
  event.Kind = cutum::AudioEventKind::Footstep;
  event.SetId = 7;
  queue.Post(event);
  queue.Post(event);

  std::vector<cutum::UAudioEvent> drained;
  drained.reserve(4);
  const void *initialData = drained.data();
  Expect(queue.DrainWait(drained, 0), "drain with events");
  Expect(drained.size() == 2, "drained two");
  Expect(drained[0].Kind == cutum::AudioEventKind::Footstep, "kind intact");
  Expect(drained[0].SetId == 7, "set id intact");
  Expect(drained.data() == initialData, "caller buffer reused without realloc");
  Expect(!queue.DrainWait(drained, 10), "timeout drain empty");

  // Overflow evicts the oldest and keeps FIFO order across ring wrap-around.
  for (int i = 0; i < 6; ++i)
  {
    event.SetId = static_cast<std::uint32_t>(i);
    queue.Post(event);
  }
  Expect(queue.DrainWait(drained, 0), "drain after overflow");
  Expect(drained.size() == 4, "ring keeps capacity");
  Expect(drained[0].SetId == 2 && drained[1].SetId == 3 &&
             drained[2].SetId == 4 && drained[3].SetId == 5,
         "FIFO preserved across wrap");
  Expect(queue.DiscardedOverflow() == 2, "two dropped");

  // Multiple wrap-around cycles preserve strict FIFO ordering.
  for (int cycle = 0; cycle < 5; ++cycle)
  {
    const std::uint32_t base = static_cast<std::uint32_t>(cycle * 10);
    for (std::uint32_t i = 0; i < 7; ++i)
    {
      event.SetId = base + i;
      queue.Post(event);
    }
    Expect(queue.DrainWait(drained, 0), "cycle drain");
    Expect(drained.size() == 4, "cycle size");
    for (std::size_t i = 0; i < 4; ++i)
    {
      Expect(drained[i].SetId == base + 3 + static_cast<std::uint32_t>(i),
             "cycle FIFO order");
    }
  }
  Expect(queue.DiscardedOverflow() == 2 + 5 * 3, "cumulative overflow count");

  // A blocked consumer wakes up on the next post.
  std::atomic<bool> consumerDone{false};
  std::atomic<int> consumedCount{0};
  std::thread consumer(
      [&]()
      {
        std::vector<cutum::UAudioEvent> batch;
        if (queue.DrainWait(batch, 2000))
        {
          consumedCount.store(static_cast<int>(batch.size()));
        }
        consumerDone.store(true);
      });
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  Expect(!consumerDone.load(), "consumer still waiting");
  queue.Post(event);
  consumer.join();
  Expect(consumerDone.load(), "consumer woke");
  Expect(consumedCount.load() == 1, "consumer got the event");

  std::cout << kTestName << " OK\n";
  return 0;
}
