/**
 * Dispatch filesystem operations in the order requested by the frontend.
 * The returned promise retains the operation's failure; later operations are
 * still allowed to run so a failed save can be retried.
 */
export class OrderedFileOperations {
  private tail: Promise<void> = Promise.resolve();
  private readonly failedWrites = new Map<string, unknown>();
  private projectGeneration = 0;

  run<T>(operation: () => Promise<T>): Promise<T> {
    const result = this.tail.then(operation);
    this.tail = result.then(
      () => undefined,
      () => undefined
    );
    return result;
  }

  runInProject<T>(operation: () => Promise<T>): Promise<T> {
    const generation = this.projectGeneration;
    return this.run(() => {
      this.requireGeneration(generation);
      return operation();
    });
  }

  write<T>(
    key: string,
    document: T,
    operation: (snapshot: T) => Promise<void>,
    guard?: () => Promise<void>
  ): Promise<void> {
    const snapshot: T = JSON.parse(JSON.stringify(document));
    const generation = this.projectGeneration;
    return this.run(async () => {
      this.requireGeneration(generation);
      await guard?.();
      try {
        await operation(snapshot);
        this.failedWrites.delete(key);
      } catch (error) {
        this.failedWrites.set(key, error);
        throw error;
      }
    });
  }

  remove(
    key: string,
    operation: () => Promise<void>,
    guard?: () => Promise<void>
  ): Promise<void> {
    const generation = this.projectGeneration;
    return this.run(async () => {
      this.requireGeneration(generation);
      await guard?.();
      await operation();
      this.failedWrites.delete(key);
    });
  }

  changeRoot(operation: () => Promise<void>): Promise<void> {
    return this.run(async () => {
      if (this.failedWrites.size > 0) {
        throw new AggregateError(
          this.failedWrites.values(),
          `Cannot change project: unsaved files: ${[...this.failedWrites.keys()].join(", ")}`
        );
      }
      await operation();
      this.projectGeneration++;
    });
  }

  private requireGeneration(generation: number): void {
    if (generation !== this.projectGeneration) {
      throw new Error(
        "The project changed before the file operation completed."
      );
    }
  }
}
